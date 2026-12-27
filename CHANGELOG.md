# Version history

## [Release v0.7.0](https://github.com/afteri/trust-lang/releases/tag/v0.7.0)

Подробнее на сайте: https://trust-lang.net/ru/blog/releases/v0.7.0/
English version:   https://trust-lang.net/en/blog/releases/v0.7.0/

**Главное в релизе:** полноценная интеграция с C/C++ (нативные классы и шаблоны, `\\stdcpp\...`,
точный ABI-экспорт для замены единицы трансляции), безопасная модель памяти
(`shared`/`weak`/`unique`, `@[dependent@]`, защита стека), расширяемые классы без изменения
исходного определения, выразительная система типов, семантические диагностики с fix-it и
модульная структура с пакетами. Проверено портом LibSass (24 модуля, ~4,8 тыс. строк).

### Именованные и default-аргументы: единый binding-конвейер
- **Единый владелец привязки аргументов:** `bindCallArguments`/`gatherBoundCandidates` используются для
  свободных/статических/native функций, методов и операторов `()`/`[]`; named/default разрешены для
  native-функций, native-методов/конструкторов, перегруженных generic-функций и generic-операторов.
- **Default со ссылкой на предыдущий параметр:** `Parameter::defaultParamRefs` (только более ранние слоты;
  self/later — диагностика; `self` и ссылка на параметр в default-аргументе лямбды — явные диагностики);
  кодоген генерирует параметризованный default-аксессор, принимающий значения зависимостей; C++ default-аргумент
  для зависимого умолчания не эмитится (C++ его запрещает), а C++-default-аргументы эмитятся только хвостом
  (параметр перед зависимым default его теряет — иначе сигнатура C++ невалидна). Явные аргументы-зависимости
  и слоты default-цепочки вычисляются однократно (lambda-IIFE), включая вызовы, методы, `:T(...)` и `[]`;
  default-слот не участвует в выводе типовых параметров generic-вызова (`deduceSlots`).
- **Char-литерал в аргументах/default:** `checkArgumentFamilyMismatchForValue` (`arg_casts`) —
  единое правило семейной проверки и коэрции односимвольного литерала в `Char` для `CallExpr`,
  `DictLiteralNode`-конструкторов и default-выражений (`convertedCharType`).
- **Конструкторы:** единый `resolveRecordConstructorBound`/`resolveNativeConstructorBound` для `C(...)` и
  `:C(...)`; именованные/default-аргументы объявленных конструкторов (включая конструкторы
  record-шаблонов: сигнатура инстанцируется типом-целью инстанса, без цели — fail-closed); при отсутствии конструктора —
  агрегатная инициализация полей (`:C(.b=2, .a=1)` → C++20 designated initializers; запрет смешивания
  позиционных/именованных, ошибка пропуска поля без default, fail-closed при целевом стандарте < C++20).
- **Default-аксессоры native-интерфейсов и квалифицированных native-импортов** эмитятся свободными
  inline-функциями в глобальной области (namespace внешней библиотеки не открывается); default-выражения
  членов native-классов/шаблонов типизируются и валидируются (`analyzeCallableDefaults`).

### Плагинная архитектура бэкендов: этапы 0–3 (унификация)
- **Solver identity — факт плагина:** `SmtOps` получил `solverName`; host больше не использует `TRUST_HAS_Z3`
  (макрос плагина) и всегда верно пишет версию решателя в `*.trustcert`; имя инструмента — из `BackendId`.
- **Таблица стадий без `StageHosting`:** тело стадии — данные строки (`run`), владение выражено полем `plugin`;
  compile-time инварианты строки; `stageBodyFor` удалён.
- **Чистота контракта:** C++-специфичные входы (`representations`, `packageHeaderOf`, `mainHeaderInput`,
  `mainModuleIsMultiModule`) перенесены из `StageContext`/`BackendRequest` в `CppTarget`.
- **C++-вывод целиком в плагине ([backend.boundary-by-tool]):** проекция заголовка и пакетная эмиссия — `CppCodegenOps::generatePackage`;
  host готовит семантические данные (`buildCppHeaderInput`), пути и запись; `body_in_module_header`/
  `emit_cpp_header`/`emit_cpp_unit` как host-ABI удалены; целевые C++-факты плагин пишет через
  `BackendServices::targetFacts`.
- **Единый доступ к capability и реестру:** `backendOps<T>`/`BackendRegistry::requireOps<T>` (замена `cppOps`/
  `smtOps`/`require*Ops`), полнота таблиц рядом с определениями структур, `BACKEND_ABI_PAYLOAD_TYPES` —
  единственный источник fingerprint; `BackendRegistry` инъектируется в `Pipeline`/`BackendServices`, единая
  fail-closed проверка `requireAvailable`; ABI-поля унифицированы в camelCase.
- **Единая запись артефактов ([artifacts.source-map]):** host-сервис `writeTextArtifact` (`.smt2`/`.smt2.map`/сертификат);
  плагины файлов сами не пишут; `backend/emit.cpp` разнесён: emit-вывод — `run/emit_output.{hpp,cpp}`.
- **Контрактные тесты:** валидатор ABI (новые имена), стадии, `verify-only` без `.smt2`, `Solver`/`Verify`.

### Плагинная архитектура бэкендов: конечная унификация
- **Аудит ABI (fingerprint + capability):** `BackendAbi` несёт `abi_fingerprint` раскладки payload-структур
  (ops/запросы/артефакты); `struct_size` проверяется до чтения остальных полей. `BackendOpsKind` в
  `BACKEND_PLUGIN_LIST` отделяет вид внестадийных операций от роли. Валидация дескриптора — чистая
  `validateBackendDescriptor` (major/size/fingerprint/`id`/ops по capability/покрытие стадий), загрузчик
  и юнит-тесты используют одни правила; устаревший `.so` отвергается fail-closed.
- **Владение стадиями — данные:** `StageHosting` (Plugin/HostVerify/HostNoop), `plugin` —
  `std::optional<BackendId>`, тело строки выводится из хостинга (`stageBodyFor`, тесты могут подменить `run`);
  `coversOwnedStages` смотрит на данные таблицы, а не на указатель трамплина. `Verify` получает разрешённый
  `BackendAbi*` и берёт `smtOps(plugin)`.
- **Один владелец плана SMT:** стадия `Solver` запрашивается по `smt || verify`, получает `SmtTarget`
  опционально и всегда заполняет `StageOutputs::smt`; `Verify` читает его, а не пересоздаёт план.
  `SmtOps` сокращён до `solver_run` (`smt_generate`/`smt_print`/`smt_map` — внутренние функции плагина).
- **Единый владелец артефактов:** `PipelineResult` содержит `backend::StageOutputs artifacts` (композиция);
  потребители читают `artifacts.cpp/llvm/smt`; `CodegenRequest` больше не дублирует `deferSave`
  (единственный владелец — `CppTarget::deferSave`).
- **Закрытие контракта и инфраструктура:** [artifacts.source-map] согласован с [backend.boundary-by-tool] (оркестратор владеет target-путём/source-map,
  стадия пишет через host-сервисы; `Solver` владеет планом SMT, `Verify` потребляет `StageOutputs::smt`);
  `abi_fingerprint` покрывает все payload-структуры ABI; compile-time `static_assert`-инварианты таблицы
  стадий; типизированные аксессоры слотов (`StageContext::require*`, `BackendRequest::require*`) убрали дубли
  `EXPECT`; `BackendRegistry` + `BackendBootstrap` (RAII bootstrap до `Context`, локальный реестр для тестов);
  общий `utils::DynamicLibrary` для backend-loader и tensor-provider; `PackageHeaderResolver` типизирован;
  контрактные тесты (verify-only без `.smt2`, отказ чужого символа входа плагина); чек-лист добавления
  бэкенда и решение о закрытых слотах зафиксированы в MEMORY.

### Обратная связь LibSass-Trust (этап 2)
- **Target-directed коллекционные литералы:** `Array<Elem,N>` из `[0xEF,…]` (строгая длина без zero-fill;
  заполнение — `... expr ...`/`...`), пустой `[,]` в аргументе, вложенный `Vector<Vector<T>>`, типизация по
  цели в init/assign/return/поле/аргументах (рекурсивный материализатор + ранжирование перегрузок).
- **N3:** `Vector<T>[i]`/`Array<T,N>[i]` в generic-функции — типовые параметры, фиксированные получателем,
  не выводятся повторно (`templateParamsNeedingDeduction`).
- **DEF-3:** forward-метод `:= ...;` в теле класса завершается определением позже в классе.
- **DEF-2:** семантическая default-конструируемость базы (диагностика заранее, до C++); `Base.field = v` в
  конструкторе — предупреждение `-Wbase-field-init` с fix-it `self.field`.
- **DEF-5:** унаследованное поле по короткому имени — fix-it `self.<field>`.
- **Единая индексация строковых типов (C++ `UInt64` + `npos`):** `Str*` (`find/rfind/find_first_of/find_last_of/find_first_not_of/find_last_not_of`),
  `StrSpan`/`ByteSpan` (`find`) возвращают `UInt64` и константу `npos` (`StrChar::npos`, `StrSpan::npos`, …);
  обёртки `npos → -1` удалены, привязки прямые (`%find`/…); `std::string`/`std::string_view` несут `npos`;
  знаковая позиция для поиска не используется.
- **Диагностика перегрузок:** список кандидатов (notes) для всех неуспехов; DEF-4 fix-it `:StrChar("a")`/
  `:Char(0x61)`; N4 — подавление каскада при невалидной сигнатуре.

### Унификация шаблонов и деструкторы (T1–T5)
- **Единый валидатор типовых аргументов шаблонов ([fact.single-derivation]):** арность (с учётом объявленных дефолтов) и границы
  (`<T:Bound>`) проверяются ОДНИМ входом `validateTemplateArgs` (`types/call/template_bound.hpp`) для record-
  и native-шаблонов; двойная процедура в резолвере удалена.
- **Обобщённый CTAD шаблона-типа:** `deduceNativeTemplateCtorInstance` (`types/call/template_instance.hpp`)
  выводит инстанс из конструктора двумя формами — элемент источника по объявленному `value_type` (итераторы/
  курсоры) ИЛИ позиционно из типов фактических аргументов (`pair(k,v)` → `pair<typeof k, typeof v>`).
- **Виртуальный деструктор `@[virtual@] ~Имя()`:** грамматика принимает деструктор с ведущими атрибутами
  (новая продукция `attr TILDE name call ...`); эмитится C++ `virtual ~C`. Обычный `~Имя()` — без изменений.

### Диагностика парсера и AST
- **TL-0024: пропущенный `;` после маркера видимости в теле класса — ошибка + fix-it.** `::`/`_::`/`__::`
  без завершающего `;` больше не сливается со следующим именем в квалифицированное `__::name`
  (что молча делало поле статическим): выдаётся локализованная диагностика
  `AstMemberVisibilitySemicolon` с fix-it вставки `;` (fail-closed).
- **TL-0018: `cond ? a : b` — специализированная диагностика вместо optional-маркера.** `?` в позиции
  выражения даёт `TernaryConditionalUnsupported` («conditional operator '?:' is not supported; use an
  'if (cond) { … } else { … }' statement instead») с локацией; `?` в позиции типа по-прежнему
  `OptionalInTypePosition`. Тернарный оператор не вводится.
- **C++-битовые операторы — точная диагностика с fix-it.** `|=`/`&=`/`^=` (составных битовых в языке
  нет) → `NaturalBitwiseCompoundAssign` с fix-it переписывания `a = a .|. b` (текст LHS — из источника);
  унарный `~` в позиции операнда → `NaturalBitwiseNot` с fix-it `.~.`; бинарные `&`/`|`/`^` — прежний
  `NaturalBitwiseForm` (пунктирная форма). Лексер/грамматика НЕ расширяются (проверка по тексту).

### Справка и DSL-макросы
- **`-Whelp-dsl-full`** — список DSL-макросов с ПОЛНЫМ текстом док-комментариев (`-Whelp-dsl` — первая
  строка). Исправлена печать хвостовых доков (`##<`) макроопределений. Добавлен пустой макрос-шпаргалка
  `@portingGuide` — краткие принципы синтаксиса при портировании C++ (виден в `-Whelp-dsl`).

### Экспорт в C/C++ (`@[export@]`)
- **`@[export("name")@]` без `::` — C-ABI-символ как синоним для линкера (Model B(b)):** реальное
  trust/C++-имя сохраняется (заголовок/интерфейс согласованы, внутренняя линковка — реальное имя),
  внешний символ `name` публикуется `asm`-меткой (без обёртки, нулевая стоимость). Типы, несовместимые
  с C ABI (строки/классы/шаблоны), — ошибка по умолчанию. Имя с `::` — прежнее C++-linkage
  (namespace-переименование).

### Ссылки
- **`~>`/`~>?` от `shared<Base>` сохраняют вид ссылки:** результат `shared<Der>`/`Optional<shared<Der>>`
  через `dynamic_pointer_cast` + `Shared::from_shared_ptr` (control block не срезается); `~~>` — точное
  совпадение динамического типа (typeid).

### Синхронизированные ссылки
- **Ковариантность `AccessShared<Derived>` → `AccessShared<Base>`** (совпадает эффективный замок): общий
  control block ⇒ ОДИН замок на объект (включая ромб), динамический тип объекта не срезается; работает в
  позициях init/assign/return/arg. `trust::AccessShared<V,Policy,Impl>` хранит `shared_ptr<AccessCell<Lock>>`
  (носитель замка, НЕ зависит от значения) + типизированный view; значение и замок — в ОДНОЙ аллокации.
  Разные механизмы доступа (`Impl` иначе `Policy`) — запрет (fail-closed). Единый предикат эффективного
  замка — `types/access_policy.hpp::effectiveLockOf`; правило ковариантности — `isCovariantRefConversion`.


### Вывод кодогена: один TU на пакет + модуль-уникальные внутренние имена
- **Тела модулей агрегируются в один `.cppt`** (`<stem>-modules.cppt`) — один TU на пакет модулей вместо
  отдельного файла на модуль; интерфейс каждого модуля остаётся по-модульным (`<enc>.hppt`). Рост числа
  единиц трансляции по числу модулей устранён.
- **Лимит выходных файлов — 128** (`LocationPack::FILE_BITS_OUTPUT` 5→7; выходной индекс хранится напрямую,
  входной индекс — 10 бит). Контракт представления ([representation.versioned-with-compiler]).
- **Внутренние (не экспортируемые) имена — модуль-уникальный суффикс `__<enc>`** вместо C++ anonymous
  namespace: file-private функции/переменные/типы (в т.ч. из `__::`) получают суффикс модуля-владельца —
  изоляция одноимённых внутренних символов при агрегации модулей в один TU.

### Касты
- **Точный динамический каст `~~>`/`~~>?`** (строгая форма каст-семьи `>`): приводит к `T` только если
  динамический тип ровно `T` (не подтип). Identity — `static_cast`; downcast по `ptr`/ref — рантайм
  `typeid`-identity (`T*` для `ptr`, значение `T` иначе); из `:Any` — `anyTypeMatchesExactly` (точный
  trust-тег); провал — исход `OutcomeMinus` (`~~>`) либо пустое `_` (`~~>?`). Upcast-только, несвязанные
  типы и by-value источник downcast — ошибка компиляции. Keyword-формы: `as_exact`/`as_exact?`. В `match`
  не входит (действие, не предикат).

### Атрибуты функций
- **`@[inline@]`** — C++-ключевое слово-спецификатор (не `[[…]]`): эмитится `inline` на функции/методе;
  `@[always_inline@]`/`@[noinline@]` (GNU `[[gnu::…]]`) поддержаны. Конфликты `inline`×`noinline` и
  `always_inline`×`noinline` (в т.ч. на методе класса) — ошибка компиляции.

### Строки и view-типы
- **Новые невладеющие view-типы:** `StrSpan`/`ByteSpan` — `(ptr,len)` без владения буфером, и
  курсор `StrCursor`. API: `size/[]/sub/slice/starts_with/find/trim`, курсор `advance/peek/matches/eat/remaining`.
  Заменяют запрещённую арифметику указателей: `ptr + n` → `sp.sub(n)`/`cursor.advance(n)`.
- **Zero-copy конверсии:** `strSpanOf(s: StrChar)`, `strSpanOfPtr(p, n)`, `byteSpanOf(p, n)`,
  `toStrCharFrom(b: ByteSpan)` с явной валидацией UTF-8.
- **`@[dependent@]`-контракт времени жизни** для view-типов; C-ABI: строка = указатель+длина.

### ABI строк и контейнеров
- **Семейная проверка аргументов** разворачивает view-ссылку (`ref`/`ptr`/`rref`/`ptrptr`/`dependent`)
  до pointee, когда аргумент — значение. Открывает `const StrChar&`-параметры (zero-copy).
- **Импорт нативного класса с аллокатором** через алиас пользователя (`%legacy::SassString`);
  канонический `StrChar` без аллокатора ([representation.versioned-with-compiler]), allocator-aware тип — через импорт-алиас.

- **Модуль больше не входит в бинарный ABI.** C++-имя выводится только из области имён
  (`ns::f` → `ns::f`); кодированное имя модуля (``<enc>``) — лишь имя заголовка `<enc>.hpp` и база
  entry-функции `<enc>__main__`.
- **`\path::name` удалён полностью** (значение/тип/цель алиаса/using; грамматика не принимает):
  единственный механизм ввода имён — импорт + область имён. Module-алиас и module-цель `using` удалены.
- **Алиасы (единый синтаксис, LHS — только имя):** алиас идентификатора `f :- g;` / `f :- ns::g;`
  и **алиас области имён** `a :- ns::;` (цель с завершающим `::`, использование `a::name()`; область
  резолвится по видимым модулям — модульная квалификация в синтаксисе не требуется).
- **Изоляция одноимённых экспортов — область имён программиста** (`ns:: { ... }`). Одноимённые
  ОПРЕДЕЛЕНИЯ разных модулей в одной области — коллизия, диагностируемая до линкера.
- **Единый обратимый кодек trust-имени в C++-идентификатор** (`utils::encodeIdent`/`decodeIdent`)
  вместо префиксов `c_`/`cpp_`/`ru_`/`u8_`: безопасное ASCII — тождественно, прочее — маркер `_u_`;
  ключевые слова C++ экранируются. Кодек инъективен.
- `@[export("…")@]` по-прежнему задаёт явное C/C++-ABI-имя (в т.ч. `extern "C"`).
- **`@[export@]` автоматически публикует символ (default-видимость):** кодоген добавляет
  `[[gnu::visibility("default")]]` (функции и переменные) при отсутствии явного `@[visibility@]`;
  для C-linkage атрибут ставится после `extern "C"`. Экспорт виден в `nm -D` без ручного атрибута.
- **`trustc -I<dir>` пробрасывается в C++-сборку** (`build.conf` `CXXFLAGS`, путь относительно
  каталога сборки): `@[include("legacy.hpp")@]` находит заголовки легаси-проекта. `--print-link-flags`
  и генераторы pkg-config/CMake/Meson резолвят toolchain-библиотеки (включая `trust-runtime`) в
  конкретный файл, поэтому сгенерированный манифест реально линкуется у внешнего потребителя.
- **`--shared-lib`/`--link-runtime shared`** линкуют PIC shared-runtime (`trust-runtime.so`), а не
  non-PIC `trust-runtime.a`: сборка `.so` больше не падает на relocation.
- **`catch(_)`/`catch(...)` → `catch (...)`:** перехватываются любые исключения, включая нативные
  C++ (`std::runtime_error`), а не только `trust::OutcomeAny`; типизированные ветки и авто-catch
  исходов не изменены.
- **Имя headerless-программы валидируется:** stem обязан совпадать `[a-z0-9_]` (без краевых `_`);
  иначе — диагностика вместо невалидного C++-идентификатора entry-функции.
- **Явная форма `Vector<:Elem>`** резолвится в структурный `Vector<Elem>` (не «not a template»);
  абстрактный `:Vector` без аргументов валиден, фиксированный массив — `:Elem[N]`.
- **Доступ к значению ссылки — только через разыменование + `.`:** `x := *r; x.field` либо
  `(*r).field`/`(*r).method()`. Postfix `(...).member`/`(...).m()` парсится (новое правило грамматики);
  разыменование ссылки — встроенный deref, приоритетнее пользовательского `*` (иначе оператор целевого
  класса ложно перехватывал бы `*ref`). Инициализация shared из временного `T()` — brace `name{T()}`,
  без most-vexing-parse.
- **Печать системных исходов:** `std::formatter` для `OutcomeMinus` (печатает `what()`),
  `OutcomeAny`/`OutcomePlus` — `@print("{}", e)` компилируется.
- **Элементы строк — базовые типы `Char`/`WChar`** (C++ `char`/`wchar_t`): `StrChar`/`StrWide` используют
  их как элемент; C-строка — производный указатель `@[reftype(ptr)@] Char^`/`WChar^`
  (`const char*`/`const wchar_t*`). `c_str()/data()` обеих строк — const-методы с контрактом
  `@[dependent@]` (view в буфер строки).
- **Символьные и строковые типы — по ОДНОЙ группе; символ — не число.** Все символьные типы — группа
  `kChars` (42), все строковые — `kStrings` (43); категория обеих — `Strings`. Прежние группы
  `kChar`/`kWChar`/`kStrChar`/`kStrWide` удалены (коды 9/10/40/41 не переиспользуются). Арифметика над
  символами/строками отсутствует: приведение к числу — только явное (`:Int32(ch)`). `Data` группы — код
  семейства (не ширина): `WChar` больше не зависит от платформенного `sizeof(wchar_t)`; ширина символа —
  целевой факт `TargetContract::charWidthOf` (для `wchar_t` — по целевому triple). SMT-сорт символа —
  BitVec найденной ширины, при отсутствии C++-реализации — неинтерпретированный.
- **Семейства строк/символов: `<Element>` / `Str<Element>`.** `Char`/`Char8`/`Char16`/`Char32`/`WChar` +
  `StrChar`/`StrChar8`/`StrChar16`/`StrChar32`/`StrWChar` (Data: 1..5); `TChar`/`StrTChar` (Data=6) —
  предобъявление БЕЗ реализации, C++-проекцию выбирает код программы provider-модулем
  (`\builtin\str_tchar_wchar/u16/u32`); `SysChar`/`StrSysChar` — алиасы `WChar`/`StrWChar`. `StrWide`
  переименован в `StrWChar` (ABI). Литералы: `"…"`→StrChar, `u8"…"`→StrChar8, `u"…"`→StrChar16,
  `U"…"`→StrChar32, `L"…"`→StrWChar, `'…'`→StrTChar (префикс кодогена — по C++-типу `TChar`).
  Формат-вызов (`"…"(args)`) допустим только на `StrChar`/`StrWChar`: прочие семейства — явная диагностика
  (std::format не принимает их форматные строки).
- **Unicode-кодеки строк — единый рантайм-примитив (`@trust/unicode.hpp`).** `toNarrow()`/`toWide()` есть у
  всех семейств (у `StrChar8/16/32` — новые методы): конверсия идёт через кодовые точки, поддержаны
  суррогатные пары UTF-16 и не-BMP кодовые точки; контракт строгий — невалидная последовательность даёт
  ошибку выполнения, без подмены U+FFFD. Прежний `@trust/utf8.hpp` удалён (единственный владелец кодеков —
  `unicode.hpp`).
- **`:Any` хранит любое строковое семейство.** Быстрая ветка носителя обобщает значение по семейству:
  `std::string`/`std::u8string`/`std::u16string`/`std::u32string`/`std::wstring` (точный семейный код — в
  теге `QualType`; `sizeof(Any)` не меняется; код `StrTChar`=6 принимает любую из трёх широких форм —
  проекция выбирается программой). Извлечение (`:Str<Element>(x)`, `~`, печать) перекодирует текст
  единым кодеком; `~` на стёртом теге сопоставляет производный строковый класс с его базой.

- **Формат-вывод для всех строковых семейств.** `std::formatter`-специализации генерируемых строк
  (`StrChar/StrChar8/StrChar16/StrChar32/StrWChar/StrTChar`) форматируют ЗНАЧЕНИЕ в кодировке контекста
  (char → UTF-8, wchar_t → wide) через единый кодек; `@print` принимает и широкую формат-строку
  (`std::wformat_string`, вывод перекодируется в UTF-8). Форматной строкой могут быть только
  `StrChar`/`StrWChar`: `u8/u/U/'…'` и любое не-литеральное выражение — явная trust-диагностика
  (в т.ч. на пути `@print`).

- **`%ls` и `TChar`.** При проекции `TChar`=`wchar_t` `printf("%ls", '…')` и `s.c_str()` совместимы; при
  `char16_t`/`char32_t` — явная trust-диагностика семейства («projected as 'char16_t': %ls requires
  wchar_t»). Проекция читается у владельца целевых C++-фактов (`TypeCppFacts`), второго хранилища нет.

- **Кросс-семейный аргумент вызова — явная диагностика.** Единая проверка `checkArgumentFamilyMismatch`
  (`semantic/typer/arg_casts`, при разрешённой сигнатуре: методы/нативные перегрузки) и её вызов в
  `typeNativeCall` для ЕДИНСТВЕННОЙ нативной сигнатуры (у этой ветки нет `resolvedSignature`). Раньше
  `f(L"x")` при параметре `StrChar` проходил семантику и падал только в C++ (`checked_cast`). Предикат
  семейства — `types/group.hpp::isCharStringFamilyGroup` (единственный). Прямой каст `:Str<Element>(s)`
  между семействами также отвергается (конверсия — методы; источник `:Any` разрешён).

- **Смешение семейств в литерале коллекции — ошибка.** Единый `resolveUnionType` (`container_typer`) при
  ненулевом узле-литерале диагностирует разные семейства одной группы (`isCharStringFamilyGroup`) —
  `["a", u"b"]`/`:Array(...)`/тензорный инициализатор; гетерогенность ГРУПП (число+строка) остаётся
  замкнутым variant (T2). Контекст не-литерала (enum/destructuring) передаёт `nullptr` — там правило
  смешения семейств не применяется.

- **Optional у параметров и пустой аргумент.** Маркер `a? : T` у параметра материализует `Optional<T>`
  (тип символа в теле функции); пустое значение `_`/`none` в optional-позиции аргумента эмитится как
  `std::nullopt` (а не C++-идентификатор `_`).
- **Доступ к члену через ссылку — только после явного разыменования.** `b.field`/`b.method()` на
  `shared`/`weak`/`unique`/`ptr`/`ptrptr`/`locker` диагностируется (`SemanticReferenceMember`),
  а не транслируется в неверный C++ `(b).field`; `(*b).field = v` — присваивание через постфиксный
  член после скобок.
- **Ковариантность умных/сырых ссылок.** `shared<Derived>` → `shared<Base>` (по подтипу, control block
  сохраняется; `trust::Shared` получил конвертирующий конструктор) и `ptr<Derived>` → `ptr<Base>` в
  позиции аргумента.
- **Импорт нативного класса:** `Name ::- %Cpp { ... }` — проекция C++-класса (алиас, обёртка не
  генерируется, ABI сохраняется); `Name ::= %Cpp { ... }` — новый номинальный класс (C++-обёртка) с
  предупреждением `-Wnative-import-alias`.
- **`-l<lib>` из CLI** вливается в линковку (`build.conf`/`--print-link-flags`) наравне с `@[link(...)@]`.
- **Keywords:** `true`, `false`, `finally` допустимы без `@` (добавлены в дефолтный список keywords).

### Диагностики: позиционные опции и per-participant рекурсивные ссылки
- **Позиционные source-опции (`@_OPTION_`/`@_OPTION_PUSH_`/`@_OPTION_POP_`, модель Clang DiagStateMap /
  GCC classifier):** `Options` хранит таблицу переходов `(файл, offset) → состояние` (иммутабельные
  overlays; база CLI/драйвера не мутируется); `reportWithOptions`/`emitExplicit` резолвят severity по
  локации диагностики, поэтому поздние проходы (`finalize`) уважают локальную прагму; файлы изолированы,
  `PUSH/POP` восстанавливает и feature-флаги. Терм прагмы получает реальную локацию вызова в
  `Parser::GetNextToken` (по токенам буфера до `pragmaEval`), т.к. `ParseTerm` пере-разбирает её в
  синтетическом источнике «parselexem».
- **`-Wrecursive-shared` — per-participant:** диагностика выдаётся на каждое owning-`shared`-поле участника
  цикла (self=1, перекрёстный/длинный=N; порядок по диапазонам; диапазон поля через `declId`). Локальное
  подавление — позиционное; для перекрёстного цикла требуется подавить каждого участника. `unique`/`value`-циклы
  остаются жёсткими ошибками.

### Семантика ссылок: явный `&?` для weak и единый `&`-заём
- **`&? expr`** — единственный способ создать `weak` из `shared` (операнд обязан быть `shared`; иначе
  `SemanticWeakRequiresShared`); `& shared` больше НЕ создаёт weak, а даёт зависимый заём хендла
  (`dependent<shared<T>>`, C++ `Shared<T>&`).
- **`& expr`** — единый address-of/borrow lvalue (`dependent`) из value/`dependent`/`shared`/`weak`;
  `& unique` по-прежнему запрещён. `&*`/`&!` в позиции выражения — ошибка (маркеры объявления).
- Операции вынесены в таблицу `RefType × операция` (`kObserveWeak` → `kMakeWeak` только для `shared`;
  `kAddressOfLvalue` для `shared` → `kMakeDependent`); обходной хак `SemanticTaking` удалён; fix-it
  неявного `shared → weak` указывает `&?`.

## [Release v0.6.0](https://github.com/afteri/trust-lang/releases/tag/v0.6.0)

Подробнее на сайте: https://trust-lang.net/ru/blog/releases/v0.6.0/
English version:   https://trust-lang.net/en/blog/releases/v0.6.0/


## [Release v0.5](https://github.com/afteri/trust-lang/releases/v0.5.0))

Complete rework of the project's code base with a name change (** NewLang -> TrustLang**).
This release is the first after the switch to agent-driven development and is intended
to capture the state after a fundamental architecture refactoring.

Currently only a minimal set of language instructions is implemented (variable and
function declarations, built-in code blocks, etc.), as the main focus is on building
a full ecosystem: a VS Code plugin, and LSP and DAP servers for code debugging.

### Standard features (as in conventional compiled languages)
- Transpilation to C++ followed by build via generated Makefile.
- Lexical and syntax analysis using Flex/Bison.
- Macroprocessor and DSL macros.

### Project-specific features
- **Transparent display of generated code fragments:** a built-in source map (trust <-> C++)
  embedded into the ELF `.debug_trust_map` section; LSP and DAP allow navigation between
  the source trust code and the generated C++, and setting variable values in both files.
- **VS Code extension:** syntax highlighting and LSP integration.
- **LSP server (`trust-lsp`):** Go to Definition, hover, inlay hints, document links,
  incremental synchronization and debounce.
- **DAP server (`trust-dap`):** prototype debugging via GDB/MI with trust <-> C++ position translation.
- **Solver (SMT-LIB 2):** prototype formula generation and optional Z3 integration for formal
  verification (Trust Checking).

## [Release v0.4 (23.03.2024)](https://github.com/rsashka/newlang/releases/tag/v0.4.0))

## New features and changes in the syntax of NewLang v0.4
- Reworked the definition of object types using [prefix naming (sigils)](https://newlang.net/docs/syntax/naming/)
- Interrupting the execution flow and returning can now be done for [named code blocks](https://newlang.net/docs/ops/throw/).
- Simplified the syntax for importing [native variables and functions (C/C++)](https://newlang.net/docs/types/native/)
- Stabilized the syntax for [initializing tensor, dictionary, and function argument values](https://newlang.net/docs/ops/create/#comprehensions) with initial data.
- Added built-in macros for writing code using keywords in a [DSL style](https://newlang.net/docs/syntax/dsl/)

## New compiler features (nlc)
- Completely redesigned the macroprocessor.
- Reworked the compiler architecture with division into parser, macroprocessor, syntax analyzer, interpreter, and code generator.

## Miscellaneous
- The documentation [website](http://newlang.net) has been translated to [Hugo](https://gohugo.io/) and made bilingual.
- Instead of binary builds, a section [Playground and example code](https://newlang.net/playground/) has been added to the website for small experiments.
- Transition to clang-16 has been completed (transition to clang-17 and newer is planned after full implementation of coroutines and support for extended floating-point number formats).
- The number of project contributors has increased to more than one!

------

## [Релиз v0.3 (07.11.2022)](https://github.com/rsashka/newlang/releases/tag/v0.3.0)

### Новые возможности и изменения в синтаксисе NewLang v0.3

- Простые чистые функции удалены.
- Зафиксирован синтаксис операторов проверки [условия](https://newlang.net/ru/ops.html#условный-оператор) и [циклов](https://newlang.net/ru/ops.html#операторы-циклов). 
- Оператор цикла **while** теперь поддерживает конструкцию [**else**](https://newlang.net/ru/ops.html#операторы-циклов).
- В синтаксис NewLang добавлены [пространства имен](https://newlang.net/ru/syntax.html#пространства-имен).
- Реализована часть концепции ООП и добавлена поддержка [определения классов](https://newlang.net/ru/type_oop.html).
- Переработана идеология [возвратов из функции и обработки исключений](https://newlang.net/ru/newlang_doc.html#операторы-прерывания-выполнения-оператор-возврата).

### Разное версии 0.3

- Выполнен переход на clang 15
- Реализован вызов функций с помощью libffi
- Сделана полноценная поддержка Windows

------

## [Релиз 0.2 (11.08.2022)](https://github.com/rsashka/newlang/releases/tag/v0.2.0)

### Новые возможности и изменения в синтаксисе NewLang 0.2

- Добавлены макросы (появилась возможность использовать более привычный синтаксис на основе ключевых слов)
- Реализованы итераторы
- Добавлен новый тип данных - рациональные числа не ограниченной точности
- Многострочные комментарии стали вложенными
- Имена встроенных типов переименованы с указанием размерности

### Другие важные изменения в версии 0.2

- Вместо использования gcc перешел на clang, а libffi замененил на JIT компиляцию вызова для нативных функций
- В релиз добавлены бинарные сборки для Linux
- Начало портирования кода на Windows

------

## [Релиз 0.1 (24.06.2022) - первая публичная версия](https://github.com/rsashka/newlang/releases/tag/v0.1.0)

- Представление общей концепции языка
- Сборка тестов и примеров под Linux из исходников
