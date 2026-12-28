#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace trust {

namespace attr {

// ЕДИНСТВЕННЫЙ атрибут иммутабельности данных ('^' в имени); FuncConst/FuncPure относятся к
// эффектам/чистоте функций (другой смысл). Comptime — ось ВРЕМЕНИ вычисления (ортогональна
// Const): C++-квалификатор выводится из carrier × Comptime × Const
// (функция → consteval; объект+Const → constexpr; объект без Const → constinit).
inline constexpr std::string_view Const = "const";
// `@[mutable@]` на ПОЛЕ: поле эмитится C++ `mutable` — его можно писать из const-метода
// (`^`/`@[const@]`). Запись НЕпомеченного поля из const-метода — ошибка (классический C++).
// Отдельной отметки `@[mutable@]` для МЕТОДОВ нет: метод const при `^`/`@[const@]`, иначе мутирующий.
inline constexpr std::string_view Mutable = "mutable";
inline constexpr std::string_view Pure = "pure";
inline constexpr std::string_view Send = "send";
inline constexpr std::string_view Sync = "sync";
inline constexpr std::string_view Thread = "thread";
// Обязательство межпоточной синхронизации ДОСТУПА — АТРИБУТ ТИПА (тип переменной/поля/параметра).
// В теле потока снимает требование синхронизирующей политики доступа у ссылочного параметра.
// Для `shared`/`weak` согласуется с политикой доступа (AccessSingleThread + `@[thread_safe@]` —
// противоречие). Обрабатывается анализатором (semantic/ref/thread_check).
inline constexpr std::string_view ThreadSafe = "thread_safe";
inline constexpr std::string_view Optional = "optional";
inline constexpr std::string_view NoExcept = "noexcept";
// Opt-out проверки границ индексного доступа: `obj @[inbounds@] [i]` эмитит прямой `obj[i]`
// вместо проверяемого `trust::seq_at(obj, i)` (отрицательный отсчёт/проверка диапазона снимаются).
// Применим ТОЛЬКО к оператору индексации `[]`; ответственность за корректность индекса — на
// пользователе (opt-in непроверяемого доступа). Обрабатывается кодогенератором.
inline constexpr std::string_view Inbounds = "inbounds";
// `@[noreturn@]` — стандартный C++11-атрибут ([[noreturn]]): анализ тела доказывает, что функция не
// возвращает управление (все пути бросают/зацикливаются). `@[willreturn@]` — analysis-only контракт
// «все пути возвращают управление»: в C++ source-level аналога нет (IR-атрибут willreturn — LLVM),
// эмиссии не имеет; источник для будущего LLVM-бэкенда.
inline constexpr std::string_view NoReturn = "noreturn";
inline constexpr std::string_view WillReturn = "willreturn";

// Подсказки горячести пути (стадия `Optimize`): `@[hot@]` — специализировать (де-эрэйз многовариантного
// параметра разрешён), `@[cold@]` — НЕ специализировать (уровень представления выбирается по набору
// типов общим правилом). Оба взаимоисключающи.
inline constexpr std::string_view Hot = "hot";
inline constexpr std::string_view Cold = "cold";

// Без аргумента - limit (макс. размер стека функции из .stack_sizes + reserve); с целым N -
// явный размер свободного места (check_overflow(N)). На функции вставляет проверку ПЕРЕД каждым
// вызовом; отдельные явные функции: %stack_check/%stack_check_limit/%set_reserve*.
inline constexpr std::string_view StackCheck = "stack_check";

// ОДИН строковый параметр - имя библиотеки (`@[link("m")@]` -> `-lm`). Только статическая линковка;
// существование символа/библиотеки не проверяется (эмиссия флага линковщику).
inline constexpr std::string_view Link = "link";

// ОДИН строковый параметр - имя/директива заголовка; форму директивы (#include <...>/"...")
// определяет includeDirective (attrs/attr_args.hpp).
inline constexpr std::string_view Include = "include";

// НАЗВАНИЕ НАТИВНОГО СИМВОЛА при ЭКСПОРТЕ: ОДИН строковый параметр - C/C++-имя БЕЗ ведущего '%'
// (`@[export("fib")@]` -> C-сцепление, `@[export("ns::fib")@]` -> C++). Импорт задаётся RHS-целью
// `:= %cpp ...` и атрибута не требует; роль (импорт/экспорт) - производная от наличия определения.
inline constexpr std::string_view Export = "export";

// Переопределяемая функция сравнения в match: ОДИН строковый параметр - имя предиката
// `bool fn(T_value, T_pattern)`; вместо сравнения по значению эмитится `fn(tmp, <pattern>)`.
// Неприменим к сопоставлению по типу (`~`/`~~`/`~~~`); эмиссия всегда if/else, не switch.
inline constexpr std::string_view Matcher = "matcher";

inline constexpr std::string_view Format = "format";

// Архетип printf-строки: единственный строковый параметр атрибута `@[format("printf", ...)@]`.
// Стиль std::format — атрибут БЕЗ строкового архетипа: `@[format@]`, `@[format(1)@]`,
// `@[format(1, 2)@]` (необязательные 1-based индексы, дефолты 1 и 2).
inline constexpr std::string_view FormatPrintf = "printf";

// Вид ссылки - плоский enum RefType (types/typekind.hpp). Первый параметр - мнемоника вида
// (shared/weak/unique/ptr/mptr/ref/rref); для shared/weak опциональны РЕАЛЬНОЕ имя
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
// независимым значением снимает зависимость). Severity - -Wdependent=. См. semantic/nativeref.hpp.
// Метод с `@[dependent@]` — view-accessor: результат зависим от получателя. Пара const/non-const
// перегрузок (напр. `data^()`/`data()`) источник НЕ мутирует (не-const форма лишь даёт изменяемый
// доступ); мутацией считается не-const метод БЕЗ аналогичного const-метода.
inline constexpr std::string_view Dependent = "dependent";

// Тип-шаблон — КОНТЕЙНЕР: объявляет, что его типовые аргументы — потенциальные элементы,
// поэтому контейнер с зависимым элементом сам является носителем зависимостей
// (`Vector<std::string_view>`, `Optional<std::string_view>`, `map<K,std::string_view>` и др.). Ставится на объявление
// шаблона (нативный `::-`/`=`-шаблон, record-шаблон); инстансы наследуют через `templateOf`.
// Элементы читаются из типовых АРГУМЕНТОВ инстанса (не из `value_type`). См.
// `types/registry/dependent_type.hpp`.
inline constexpr std::string_view Container = "container";

// Единый контракт ссылки для ИМПОРТИРУЕМОГО шаблона/класса (`.src`, нативный `::-`):
// `@[ref_contract(<ownership>)@]`, ownership ∈ intrusive|shared|unique|weak|raw|ref|value.
// Capability выводятся из единой таблицы `RefType × RefOperation` ([fact.owner]/[reference.operation-contract]). Наследуется
// инстансами через `templateOf`; разрешение — `types/registry/reference_contract_of.hpp`.
inline constexpr std::string_view RefContract = "ref_contract";

// Метод-контейнер, после вызова которого все хранимые элементы удаляются безусловно
// (напр. `.clear()`): зависимость получателя от источников его view-элементов снимается.
// Не ставится на частичное удаление (`pop_back`/`erase`) — там зависимость консервативно
// сохраняется. См. semantic/ref/dependent_flow.cpp.
inline constexpr std::string_view Releases = "releases";

// Невладеющий view над данными со статическим временем жизни (литерал/статический буфер):
// `std::span`, `std::string_view`. Capability вычисляется автоматически по
// структуре нативного импорта; ручная пометка проверяется с явной диагностикой.
inline constexpr std::string_view StaticView = "static_view";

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
// Обычный C++ `inline` (ключевое слово-спецификатор): разрешает множественные определения и
// подсказывает встраивание. `@[always_inline@]`/`@[noinline@]` — GNU-подсказки (`[[gnu::…]]`).
inline constexpr std::string_view Inline = "inline";
// Ось времени вычисления: значение/функция вычисляются на компиляции. C++-квалификатор —
// из carrier × Comptime × Const (см. комментарий вверху файла).
inline constexpr std::string_view Comptime = "comptime";

// `@[cpp_std("c++NN")@]` — ДЕКЛАРАТИВНОЕ требование минимального стандарта ЦЕЛЕВОГО C++ для
// использования объявления (функции/типа/переменной): напр. `@[cpp_std("c++17")@]` на
// `std::filesystem::path`. Кодоген отвергает использование под более низким `--cpp-standard`
// (fail-closed, диагностика semantic `SemanticCppStandardTooLow`). Значение — уровень из `target/cpp_standard.hpp`.
inline constexpr std::string_view CppStd = "cpp_std";
inline constexpr std::string_view ThreadLocal = "thread_local";

// Корутина; на ФУНКЦИИ — тело корутины, на ТИПЕ/ШАБЛОНЕ — экземпляры являются frame-типами.
// Необязательные параметры объявляют ВОЗМОЖНОСТИ frame-типы (`@[coroutine(awaitable, yieldable)@]`):
// `awaitable` — у типа есть `operator co_await`; `yieldable` — promise поддерживает `co_yield`.
// Возможности объявляются ТОЛЬКО на объявлении типа; проверки тела — по ним (метки в TypeSystem).
inline constexpr std::string_view Coroutine = "coroutine";

// Токены возможностей в параметрах `@[coroutine(...)@]` — объявляют API нативной frame-типы:
// `awaitable` — есть `operator co_await`; `yieldable` — promise поддерживает `co_yield`.
inline constexpr std::string_view CoroutineAwaitable = "awaitable";
inline constexpr std::string_view CoroutineYieldable = "yieldable";

// Метка ожидаемости `@[awaitable@]` — для НЕ-frame awaiter-объектов (результат — типовой аргумент 0,
// у не-шаблонного класса — Void). Frame-типы объявляют ожидаемость параметром `@[coroutine(awaitable)@]`:
// frame-тип сам по себе awaitable НЕ является (генераторы — frame без `operator co_await`).
inline constexpr std::string_view Awaitable = "awaitable";

// Полиморфизм: `@[virtual@]` — виртуальный метод (без тела — чисто виртуальный слот),
// `@[override@]` — переопределение виртуального метода базы. Реализованы анализатором типа
// (`record_decl_analyzer`) и кодогеном (`virtual`/`override`/`= 0`).
inline constexpr std::string_view Virtual = "virtual";
inline constexpr std::string_view Override = "override";
// `@[supersede@]` — свободная функция в области имени типа (`Type:: { ... }`) явно заменяет
// (переопределяет) существующее определение члена типа той же сигнатуры. Отлично от
// `@[override@]` (виртуальные методы/наследование). Проверяется семантикой
// (`func_decl_analyzer`); в C++ не эмитится — вызов идёт обычной свободной функцией.
inline constexpr std::string_view Supersede = "supersede";
// `@[final@]` — C++ `final`: на методе запрещает переопределение в наследниках (метод обязан
// быть виртуальным), на типе (:Class) запрещает наследование. Реализованы анализатором типа и
// кодогеном (`final`).
inline constexpr std::string_view Final = "final";
// Класс наследует std::enable_shared_from_this<C>: в методах доступны интринсики
// `shared_from_this()` / `weak_from_this()` (K1 REFType.md §8; control block привязывает
// Shared при создании через shared).
inline constexpr std::string_view EnableSharedFromThis = "enable_shared_from_this";

// ISO C++ standard attributes: emitted in the standard `[[...]]` form. These are the
// attributes used by C++ code and the standard library; the semantics also carry an
// optional reason string for nodiscard/deprecated.
inline constexpr std::string_view NoDiscard = "nodiscard";
inline constexpr std::string_view Deprecated = "deprecated";
inline constexpr std::string_view MaybeUnused = "maybe_unused";
// Applies to a non-static data member only: it may share an address with another member.
inline constexpr std::string_view NoUniqueAddress = "no_unique_address";
// Branch hints: only on an `if` statement. `likely` annotates the then-branch,
// `unlikely` marks it unlikely; both on one statement are contradictory.
inline constexpr std::string_view Likely = "likely";
inline constexpr std::string_view Unlikely = "unlikely";

// GNU vendor attributes: emitted as `[[gnu::...]]` (GNU namespace in the standard
// attribute syntax, supported by both clang and g++ of the target matrix).
inline constexpr std::string_view AlwaysInline = "always_inline";
inline constexpr std::string_view NoInline = "noinline";
inline constexpr std::string_view Flatten = "flatten";
inline constexpr std::string_view Used = "used";
inline constexpr std::string_view Unused = "unused";
// One string argument: default|hidden|protected|internal.
inline constexpr std::string_view Visibility = "visibility";
// One integer argument: positive power of two.
inline constexpr std::string_view Aligned = "aligned";
inline constexpr std::string_view Packed = "packed";
// One string argument: non-empty native section name.
inline constexpr std::string_view Section = "section";

} // namespace attr

/// Носитель атрибута — единый перечень для матрицы применимости (`attrs`) и семантики.
enum class AttrCarrier : std::uint8_t {
    Variable,                        ///< переменная уровня модуля/namespace
    LocalVariable,                   ///< переменная тела функции (автоматическая, нет non-local storage)
    Field,                           ///< нестатическое поле record/class
    StaticMember,                    ///< статический член типа
    Parameter,                       ///< параметр функции/метода
    ReturnType,                      ///< тип возврата функции
    Function,                        ///< свободная функция
    Method,                          ///< метод типа
    BaseClass,                       ///< база класса в списке наследования (носитель `@[virtual@]`)
    FunctionAlias,                   ///< алиас имени (`:-`); C++-декларации не порождает
    NativeImport,                    ///< нативный импорт функции (`:= %cpp ...`); C++-декларация из заголовка
    Type,                            ///< record/enum/variant/нативный класс (есть C++-декларация)
    TypeAlias,                       ///< `::=` номинальный тип (эмитится как `using`)
    TypeSynonym,                     ///< `::-` / именованный набор (C++-сущности нет)
    TypeUsage,                       ///< тип-использование (аннотация переменной/параметра)
    NativeMember,                    ///< член нативного класса-интерфейса (C++-декларации нет)
    EnumMember,                      ///< член `:Enum`/`:Variant` (static const член генерируемого struct)
    DestructureNonDeclarationTarget, ///< цель деструктуризации без объявления (skip `_`, `=`, rest-мутация)
    LiteralElement,                  ///< элемент литерала словаря/массива (не объявление)
    LambdaCapture,                   ///< захват лямбды `[x]` (не C++-декларация с атрибутами)
    IfStatement,                     ///< `if`
    Statement,                       ///< прочие операторы (likely/unlikely неприменимы)
    Count
};

[[nodiscard]] constexpr std::uint64_t attrCarrierBit(AttrCarrier carrier) noexcept {
    return std::uint64_t{1} << static_cast<unsigned>(carrier);
}

/// Маска «любой носитель» — для атрибутов, применимость которых проверяет её владелец.
[[nodiscard]] constexpr std::uint64_t allAttrCarriers() noexcept {
    return attrCarrierBit(AttrCarrier::Count) - 1;
}

/// Вид аргумента, валидируемый единой матрицей.
enum class AttrArgKind : std::uint8_t { None, Visibility, Alignment, Section, CppStandard };

/// Одна запись единой compile-time таблицы встроенных атрибутов: имя, арность/дефолты,
/// носители, вид аргумента, флаги обработки и специальные роли. Единственный источник истины
/// для регистрации (`AttrPool`), матрицы применимости и каталога импортёра.
struct BuiltinAttrRule {
    std::string_view m_name;
    std::array<std::string_view, 3> m_defaultParams{};
    std::uint8_t m_defaultParamCount = 0;
    std::uint64_t m_carriers = 0;
    AttrArgKind m_argKind = AttrArgKind::None;
    bool m_analyzer = false;
    bool m_codegen = false;
    bool m_scopeLevel = false; ///< допустим на области имён и распространяется на объявления
    bool m_functional = false; ///< functional-атрибут функции (func_const/func_pure/noexcept/noreturn/willreturn)
};

/// Имя носителя для диагностики (с артиклем: "a variable declaration" и т.п.).
[[nodiscard]] const char* attrCarrierName(AttrCarrier carrier) noexcept;

/// Все встроенные атрибуты проекта (порядок стабилен).
[[nodiscard]] std::span<const BuiltinAttrRule> builtinAttrRules() noexcept;

/// Запись матрицы по имени; nullptr — неизвестный (не встроенный) атрибут.
[[nodiscard]] const BuiltinAttrRule* builtinAttrRule(std::string_view name) noexcept;

} // namespace trust
