#include "attrs/attr_pool.hpp"
#include "attrs/attr_builtin.hpp"

namespace trust {

void AttrPool::registerBuiltinAttrs(AttrPool& pool) {
    // analyzer=true -> семантика, codegen=true -> транспилятор; оба сняты -> -Wunhandled-attr.

    // pure/send/sync регистрируются без потребителя: явное использование -> -Wunhandled-attr.
    // thread/thread_safe обрабатываются анализатором (semantic/ref/thread_check):
    //   @[thread]      — объявление функции-тела ПОТОКА (её ссылочные параметры обязаны нести
    //                    @[thread_safe]); обработчик ошибки тела (guarded-задача) — тоже тело потока
    //                    (передаётся через параметр `@[thread] H`; «0 аргументов» — C++ static_assert);
    //                    на параметре API-запуска — контракт «аргумент — ссылка на такую функцию»;
    //   @[thread_safe] — обязательство межпоточной синхронизации ссылочного параметра.
    pool.registerBuiltinAttr(attr::Pure);
    pool.registerBuiltinAttr(attr::Send);
    pool.registerBuiltinAttr(attr::Sync);
    pool.registerBuiltinAttr(attr::Thread, {}, /*analyzer=*/true);
    pool.registerBuiltinAttr(attr::ThreadSafe, {}, /*analyzer=*/true);
    pool.registerBuiltinAttr(attr::Const, {}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Mutable, {}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Optional, {}, /*analyzer=*/true, /*codegen=*/true);
    // @[inbounds] на индексном операторе: применимость проверяет анализатор, эмиссию (прямой `[]`
    // вместо trust::seq_at) выполняет кодогенератор.
    pool.registerBuiltinAttr(attr::Inbounds, {}, /*analyzer=*/true, /*codegen=*/true);
    // noexcept: анализатор выводит/проверяет «тело не может бросить» (semantic/verify/function_attrs),
    // кодоген эмитит квалификатор noexcept.
    pool.registerBuiltinAttr(attr::NoExcept, {}, /*analyzer=*/true, /*codegen=*/true);
    // Подсказки горячести: cost-model `Optimize` ПЛЮС C++-эмиссия [[gnu::hot]]/[[gnu::cold]].
    pool.registerBuiltinAttr(attr::Hot, {}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Cold, {}, /*analyzer=*/true, /*codegen=*/true);
    // Пустой дефолт-параметр = wildcard (любое значение), см. Attr::matches_params.
    pool.registerBuiltinAttr(attr::StackCheck, {std::string_view{}}, /*analyzer=*/true, /*codegen=*/true);
    // func_const/func_pure — эффекты тела: анализатор выводит/проверяет их (semantic/verify/function_attrs),
    // кодоген эмитит C++-квалификаторы.
    pool.registerBuiltinAttr(attr::FuncConst, {}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::FuncPure, {}, /*analyzer=*/true, /*codegen=*/true);
    // inline: C++-ключевое слово-спецификатор (не атрибут) — кодоген эмитит `inline` на функции.
    pool.registerBuiltinAttr(attr::Inline, {}, /*analyzer=*/true, /*codegen=*/true);
    // comptime: ось времени вычисления. Применимость (carrier) — `semantic/decl/attr_applicability`;
    // C++-квалификатор (consteval/constexpr/constinit) выводит кодоген из carrier×comptime×const.
    pool.registerBuiltinAttr(attr::Comptime, {}, /*analyzer=*/true, /*codegen=*/true);
    // cpp_std: декларативное требование стандарта целевого C++ для объявления. Аргументы:
    //   @[cpp_std("c++NN")]             — минимальный стандарт;
    //   @[cpp_std("c++NN", "c++MM")]    — плюс стандарт, в котором объявление deprecated/удалено.
    // Аргументы валидирует семантика; распространение по области и приоритет локального —
    // конвертер (termToAst); проверку при использовании выполняет кодоген.
    pool.registerBuiltinAttr(attr::CppStd, {std::string_view{}, std::string_view{}}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::ThreadLocal, {}, /*analyzer=*/true, /*codegen=*/true);
    // noreturn: анализатор выводит/проверяет «тело не возвращает управление», кодоген эмитит [[noreturn]].
    pool.registerBuiltinAttr(attr::NoReturn, {}, /*analyzer=*/true, /*codegen=*/true);
    // willreturn — analysis-only (в C++ source-level аналога нет): контракт «все пути возвращают управление».
    pool.registerBuiltinAttr(attr::WillReturn, {}, /*analyzer=*/true, /*codegen=*/false);

    pool.registerBuiltinAttr(attr::Coroutine, {std::string_view{}, std::string_view{}}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Awaitable, {}, /*analyzer=*/true, /*codegen=*/false);
    pool.registerBuiltinAttr(attr::Link, {std::string_view{}}, /*codegen=*/true);
    // include: заголовок + опциональные окна целевого стандарта `[min, removed)` (полная аналогия с
    // `@[cpp_std]`): @[include("hdr")], @[include("hdr","c++20")], @[include("hdr","c++20","c++26")].
    // Три wildcard-параметра → допустимо 1..3 аргумента (аргументы валидирует семантика).
    pool.registerBuiltinAttr(attr::Include, {std::string_view{}, std::string_view{}, std::string_view{}}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Export, {std::string_view{}}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Matcher, {std::string_view{}}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Reftype, {std::string_view{}, std::string_view{}, std::string_view{}},
                             /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Deleter, {std::string_view{}}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Dependent, {}, /*analyzer=*/true, /*codegen=*/false);
    pool.registerBuiltinAttr(attr::Pin, {}, /*analyzer=*/true, /*codegen=*/false);
    pool.registerBuiltinAttr(attr::Lifetime, {std::string_view{}, std::string_view{}}, /*analyzer=*/true, /*codegen=*/false);
    pool.registerBuiltinAttr(attr::Format, {attr::FormatPrintf, std::string_view{}, std::string_view{}}, /*analyzer=*/true);
    pool.registerBuiltinAttr(attr::Virtual, {}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Override, {}, /*analyzer=*/true, /*codegen=*/true);

    // ISO C++ standard attributes (empty wildcard default = optional reason string).
    pool.registerBuiltinAttr(attr::NoDiscard, {std::string_view{}}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Deprecated, {std::string_view{}}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::MaybeUnused, {}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::NoUniqueAddress, {}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Likely, {}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Unlikely, {}, /*analyzer=*/true, /*codegen=*/true);

    // GNU vendor attributes, emitted as [[gnu::...]].
    pool.registerBuiltinAttr(attr::AlwaysInline, {}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::NoInline, {}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Flatten, {}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Used, {}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Unused, {}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Visibility, {std::string_view{}}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Aligned, {std::string_view{}}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Packed, {}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Section, {std::string_view{}}, /*analyzer=*/true, /*codegen=*/true);
}

} // namespace trust
