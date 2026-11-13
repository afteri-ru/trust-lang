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
    pool.registerBuiltinAttr(attr::ReadOnly, {}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Optional, {}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::NoExcept, {}, /*codegen=*/true);
    // Подсказки горячести (потребитель — стадия `Optimize`, cost-model специализации).
    pool.registerBuiltinAttr(attr::Hot, {}, /*analyzer=*/true);
    pool.registerBuiltinAttr(attr::Cold, {}, /*analyzer=*/true);
    // Пустой дефолт-параметр = wildcard (любое значение), см. Attr::matches_params.
    pool.registerBuiltinAttr(attr::StackCheck, {std::string_view{}}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::FuncConst, {}, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::FuncPure, {}, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::FuncConstexpr, {}, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::ThreadLocal, {}, /*analyzer=*/true, /*codegen=*/true);

    pool.registerBuiltinAttr(attr::Coroutine, {std::string_view{}, std::string_view{}}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Awaitable, {}, /*analyzer=*/true, /*codegen=*/false);
    pool.registerBuiltinAttr(attr::Link, {std::string_view{}}, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Include, {std::string_view{}}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Export, {std::string_view{}}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Matcher, {std::string_view{}}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Reftype, {std::string_view{}, std::string_view{}, std::string_view{}},
                               /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Deleter, {std::string_view{}}, /*analyzer=*/true, /*codegen=*/true);
    pool.registerBuiltinAttr(attr::Borrowed, {}, /*analyzer=*/true, /*codegen=*/false);
    pool.registerBuiltinAttr(attr::Pin, {}, /*analyzer=*/true, /*codegen=*/false);
    pool.registerBuiltinAttr(attr::Lifetime, {std::string_view{}, std::string_view{}}, /*analyzer=*/true, /*codegen=*/false);
    pool.registerBuiltinAttr(attr::Format, {attr::FormatPrintf, std::string_view{}, std::string_view{}}, /*analyzer=*/true);
    pool.registerBuiltinAttr(attr::Virtual, {}, /*analyzer=*/true, /*codegen=*/false);
    pool.registerBuiltinAttr(attr::Override, {}, /*analyzer=*/true, /*codegen=*/false);
}

} // namespace trust
