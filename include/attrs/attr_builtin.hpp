#pragma once

#include <string_view>

namespace trust {

namespace attr {

// ЕДИНСТВЕННЫЙ атрибут иммутабельности данных ('^' в имени); FuncConst/FuncPure/FuncConstexpr
// относятся к эффектам/чистоте функций (другой смысл).
inline constexpr std::string_view ReadOnly = "readonly";
inline constexpr std::string_view Pure = "pure";
inline constexpr std::string_view Send = "send";
inline constexpr std::string_view Sync = "sync";
inline constexpr std::string_view Thread = "thread";
// Обязательство межпоточной синхронизации ДОСТУПА — АТРИБУТ ТИПА (тип переменной/поля/параметра).
// В теле потока снимает требование синхронизирующей политики доступа у ссылочного параметра.
// Для `shared`/`weak` согласуется с политикой доступа (AccessSingleThread + `@[thread_safe]` —
// противоречие). Обрабатывается анализатором (semantic/ref/thread_check).
inline constexpr std::string_view ThreadSafe = "thread_safe";
inline constexpr std::string_view Optional = "optional";
inline constexpr std::string_view NoExcept = "noexcept";

// Подсказки горячести пути (стадия `Optimize`): `@[hot]` — специализировать (де-эрэйз многовариантного
// параметра разрешён), `@[cold]` — НЕ специализировать (уровень представления выбирается по набору
// типов общим правилом). Оба взаимоисключающи.
inline constexpr std::string_view Hot = "hot";
inline constexpr std::string_view Cold = "cold";

// Без аргумента - limit (макс. размер стека функции из .stack_sizes + reserve); с целым N -
// явный размер свободного места (check_overflow(N)). На функции вставляет проверку ПЕРЕД каждым
// вызовом; отдельные явные функции: %stack_check/%stack_check_limit/%set_reserve*.
inline constexpr std::string_view StackCheck = "stack_check";

// ОДИН строковый параметр - имя библиотеки (`@[link("m")]` -> `-lm`). Только статическая линковка;
// существование символа/библиотеки не проверяется (эмиссия флага линковщику).
inline constexpr std::string_view Link = "link";

// ОДИН строковый параметр - имя/директива заголовка; форму директивы (#include <...>/"...")
// определяет includeDirective (attrs/attr_args.hpp).
inline constexpr std::string_view Include = "include";

// НАЗВАНИЕ НАТИВНОГО СИМВОЛА при ЭКСПОРТЕ: ОДИН строковый параметр - C/C++-имя БЕЗ ведущего '%'
// (`@[export("fib")]` -> C-сцепление, `@[export("ns::fib")]` -> C++). Импорт задаётся RHS-целью
// `:= %cpp ...` и атрибута не требует; роль (импорт/экспорт) - производная от наличия определения.
inline constexpr std::string_view Export = "export";

// Переопределяемая функция сравнения в match: ОДИН строковый параметр - имя предиката
// `bool fn(T_value, T_pattern)`; вместо сравнения по значению эмитится `fn(tmp, <pattern>)`.
// Неприменим к сопоставлению по типу (`~`/`~~`/`~~~`); эмиссия всегда if/else, не switch.
inline constexpr std::string_view Matcher = "matcher";

// Компиляйт-тайм проверка аргументов против форматной строки printf. ТРИ параметра
// `@[format("printf", <string_index>, <first_to_check>)]`, индексы 1-based (GCC-конвенция).
inline constexpr std::string_view Format = "format";

// Архетип форматной строки для @[format(<archetype>, ...)]: единый источник регистрации и проверки.
inline constexpr std::string_view FormatPrintf = "printf";

// Вид ссылки - плоский enum RefType (types/typekind.hpp). Первый параметр - мнемоника вида
// (value/shared/weak/unique/ptr/mptr/ref/rref/ptrptr); для shared/weak опциональны РЕАЛЬНОЕ имя
// класса синхронизации доступа (резолвится через TypeSystem, не строковым маппингом) и
// пер-объектный таймаут детектора (<ms|s|nano>, без суффикса - секунды). См. types/type/REFType.md.
inline constexpr std::string_view Reftype = "reftype";

// Deleter внешнего ресурса: ровно ОДИН аргумент - имя deleter-ТИПА (функтор void operator()(V*)).
// Для unique входит в тип, для shared стирается (применяется при создании через adopt);
// неприменим к не-владеющим видам. См. types/type/REFType.md §9.2.
inline constexpr std::string_view Deleter = "deleter";

// Отслеживание ЗАВИСИМЫХ данных: объект держит данные, производные от source; при мутации/
// перемещении source зависимый становится dangling. Ось независима от вида ссылки. Ставится на
// класс/тип, метод или переменную; КОПИРУЕТСЯ при создании/присваивании (переприсваивание
// независимым значением снимает зависимость). Severity - -Wborrowed=. См. semantic/nativeref.hpp.
inline constexpr std::string_view Borrowed = "borrowed";

// Стабильность адреса: адрес - часть идентичности объекта, поэтому move/copy недопустимы.
// Без параметров; авто-вывод помечается addAttr(..., manual=false). Обрабатывается анализатором.
inline constexpr std::string_view Pin = "pin";

// Область жизни невладеющего view. area (обязателен): self|param|var|named|program|thread|scope|_;
// name обязателен для param/var/named, иначе запрещён; `_` = «выведи здесь». Два wildcard-дефолта =>
// 1..2 аргумента. Обрабатывается анализатором.
inline constexpr std::string_view Lifetime = "lifetime";

// Function qualifiers / storage class: consumed by the C++ code generator.
inline constexpr std::string_view FuncConst = "func_const";
inline constexpr std::string_view FuncPure = "func_pure";
inline constexpr std::string_view FuncConstexpr = "constexpr";
inline constexpr std::string_view ThreadLocal = "thread_local";

// Корутина; на ФУНКЦИИ — тело корутины, на ТИПЕ/ШАБЛОНЕ — экземпляры являются frame-типами.
// Необязательные параметры объявляют ВОЗМОЖНОСТИ frame-типы (`@[coroutine(awaitable, yieldable)]`):
// `awaitable` — у типа есть `operator co_await`; `yieldable` — promise поддерживает `co_yield`.
// Возможности объявляются ТОЛЬКО на объявлении типа; проверки тела — по ним (метки в TypeSystem).
inline constexpr std::string_view Coroutine = "coroutine";

// Токены возможностей в параметрах `@[coroutine(...)]` — объявляют API нативной frame-типы:
// `awaitable` — есть `operator co_await`; `yieldable` — promise поддерживает `co_yield`.
inline constexpr std::string_view CoroutineAwaitable = "awaitable";
inline constexpr std::string_view CoroutineYieldable = "yieldable";

// Метка ожидаемости `@[awaitable]` — для НЕ-frame awaiter-объектов (результат — типовой аргумент 0,
// у не-шаблонного класса — Void). Frame-типы объявляют ожидаемость параметром `@[coroutine(awaitable)]`:
// frame-тип сам по себе awaitable НЕ является (генераторы — frame без `operator co_await`).
inline constexpr std::string_view Awaitable = "awaitable";

// Полиморфизм: `@[virtual]` — виртуальный метод (без тела — чисто виртуальный слот),
// `@[override]` — переопределение виртуального метода базы. Реализованы анализатором типа
// (`record_decl_analyzer`) и кодогеном (`virtual`/`override`/`= 0`).
inline constexpr std::string_view Virtual = "virtual";
inline constexpr std::string_view Override = "override";

} // namespace attr

} // namespace trust
