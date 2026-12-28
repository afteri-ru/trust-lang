# MEMORY.md

> scope: include/transpiler/emit
> role: persistent-memory
> last_reviewed: 2026-12-29
> review_period: 30

## Architecture

Кодогенерация: `CppEmitContext` разделён на именованные зоны состояния (вывод/области имён, режимы точки
эмиссии, факты объявлений `DeclFacts`, накопленные инклуды/типы/линковка, entry/single-file, привязка
результата); счётчики временных принадлежат эмиттерам. Эмиттеры — `DeclEmitter`/`StmtEmitter`/`ExprEmitter`/
`ContractEmitter` (по зонам выражений/объявлений). Внутренние диагностики кодогена — `emit/diag.hpp`.

Зависимости кодогена — порт `CodegenServices` (= единый порт прогона `RunServices`, `session/run_services.hpp`),
а НЕ `Context`: реестр типов
(`TypeReadModel`), целевой контракт/`DeclCppFacts`, пул атрибутов, опции, карта (`SourceMapWriter`) и
диагностика (`DiagnosticEngine`) передаются по ссылкам; `CppTranspiler`/`CppEmitContext` конструируются из
порта. Владелец портов — оркестратор (`Pipeline`); тесты собирают порт `codegenServices(ctx)`.

## Facts and invariants

- **⚠ Литерал строки — префикс из СЕМЕЙСТВА (Kind), а `'…'` — из C++-типа `TChar`:** `std::string`→`"…"`,
  `std::u8string`→`u8"…"`, `std::u16string`→`u"…"`, `std::u32string`→`U"…"`, `std::wstring`→`L"…"`; `std::basic_string<TChar>` (`'…'`)
  берёт префикс у ЦЕЛЕВОГО C++-типа `TChar` (`wchar_t→L`, `char16_t→u`, `char32_t→U`) через
  `TargetContract`; иной C++-тип `TChar` отвергает `semantic/verify/provider_check` (контракт провайдера).
  Формат-вызов (`"…"(args)` → `std::format`) допустим ТОЛЬКО на `std::string`/`std::wstring`.
- **⚠ Строковые операторы `+`/`*`/`*=` — `ExprEmitter::emitStringBinary`:** `+` → `(lhs + rhs)` (C++
  `operator+` строки), `*`/`*=` → рантайм-примитив `trust::str_repeat`. Строковые ЛИТЕРАЛЫ
  оборачиваются в свой C++-тип (`emitTypeName`), иначе `"-" + "-"` — арифметика указателей, а
  `str_repeat("-", n)` — вывод `char[N]` (шаблонный примитив не принимает литерал-массив).
- **⚠ `if constexpr` — по атрибуту `@[comptime@]`:** `StmtEmitter::generateIfToFile` печатает
  `if (` + `cppIfConstexpr(...)` + `cond` + `)`. `cppIfConstexpr` (`emit_common.hpp`) возвращает
  `"constexpr "` при `src.has(attr::Comptime)`, иначе пусто — обычный `if (...)` НЕ меняется.
  Keyword `constexpr` — лишь DSL-алиас атрибута `@[comptime@]`; кодоген читает только атрибут.
- **⚠ Требования целевого стандарта C++ диагностирует СЕМАНТИКА, не кодоген:** конструкции генератора
  (`CppFeature` — `target/cpp_features.hpp`: `if consteval`/`if constexpr`/`consteval`/`constinit`/
  `requires`-clause/`co_await`/`[[likely]]`/`[[no_unique_address]]`/`std::is_trivial_v`/стандартные
  атрибуты) и `@[cpp_std@]` объявлений (`effectiveDeclStdWindow`, авто-вывод из `@[include@]`)
  проверяет `semantic/verify/representation_checks` на точке использования; сообщения — `SemanticCppStandardTooLow`/
  `SemanticCppStandardRemoved`. Кодоген лишь НЕ эмитит объявление метода, чьё `@[cpp_std@]` выше
  целевого (`CppEmitContext::declaredCppStdOf`), и не строит таблицу «заголовок/библиотека → стандарт» ([fact.owner]/[target.facts-owner]).
- **⚠ Кодоген — не валидатор:** пользовательски-выразимые условия (область/скоуп, типы/позиции,
  атрибуты/экспорт, операции/вызовы, представимость) диагностирует `semantic` ДО HIR/кодогена
  (`semantic/verify/representation_checks`); внутренние контракты в кодогене — ICE (`FAULT`/`EXPECT`).
  Кодогену остаются диагностики о собственном C++-представлении (`RecordPrivateFields`, `IndexUnchecked`,
  `Codegen` — публикация тела в заголовке/нелитеральный член enum).
- **⚠ Логический литерал → `true`/`false`, НЕ целое `0`/`1`:** `Bool` — НЕ целочисленный тип (нет
  widening/арифметики), хотя и представлен 0/1. `ExprEmitter::visit_IntLiteral` при типе `Bool`
  (`true`/`false`/`yes`/`no`, `0 :Bool`/`1 :Bool`) эмитит `true`/`false` (C++-тип `bool`); голые `0`/`1`
  (тип `int`) сломали бы перегрузку функций/операторов (компилятор предпочёл бы int-перегрузку).
  Машинно-целые (не Bool) — десятичное значение (`IntLiteralForm`).
- **⚠ Init-условия:** `m_init` эмитится отдельным C++-блоком с вложенным оператором:
  `{ init; if ... else { init2; if ... } }`, `{ init; flag; while ... }`, `{ init; temp; match ... }`.
  `m_init` НЕ входит в `range()` оператора (init-объявления маппятся собственными диапазонами — без
  коллизии `mapStart`). Временные в кодогене не создаются.
- **⚠ C++-constraint из границы (`templateRequiresClause`) — ПРОЕКЦИЯ факта, не второе правило:** текст
  `requires(...)` генерируется из `TemplateParamTypeData::bound` (номинал-класс → `std::derived_from`,
  структура → `requires(T p) { ... }`, объединение → `||`, исключения класса → `&& !(...)`;
  числовые группы → ШИРОКИЙ концепт по `typeGroupOf`: `integral`/`floating_point`/`same_as`).
  **Инвариант — «никогда не сужать»**: перечислять точное множество подтипов по реестру НЕЛЬЗЯ
  (типы без C++-реализации → constraint уже контракта → ложные отказы). Менять правила членства здесь
  запрещено: истина — в semantic/types.

- **⚠ return/co_return — ОДНА конструкция:** `StmtEmitter::visit_ReturnStmt` выбирает `co_return` по
  `m_funcDecl->has_attr(attrs, attr::Coroutine)`; отдельного co_return-оператора в языке нет.
  `CoroutineYield` (`JumpStmt`) эмитится как `co_yield`; `AwaitExpr` — выражение (`co_await`), причём
  операнд frame-типа потребляется (`std::move`) по флагу `m_moveOperand`, материализованному семантикой.
- **⚠ Комбинаторы `|**|`/`|***|` — одна точка эмиссии:** `StmtEmitter::visit_When` печатает
  `co_await trust::when_all/when_any(std::move(a), ...)` (вид — `kind()`, операнды — `Sequence::m_body`);
  библиотечный `@stdlib/async/when.hpp` — точка замены реализации планировщиком.
- **⚠ Поведенческие флаги кодогена приходят ДАННЫМИ:** `-foverflow-check`/`-fcomments`/`-Wbacktrace`/`-fmacro-isolation`
  разрешает `transpiler::codegenModes` (единственная функция) в точке сборки прогона; `CppEmitContext`
  читает только `m_behavioral` и НЕ обращается к `diag::Options`/`FlagKind` ([backend.no-reanalysis]).
- **⚠ Закрытие тела функции (`}`/`;`) НЕ печатает собственный `\n`:** перевод строки между членами
  класса (`emitCppClass`) и out-of-line определениями (`emitOutOfLineMethods`) добавляет КОНТЕЙНЕР
  (`ensureTrailingNewline`), а не `generateFuncDeclToFile` — иначе хвостовой док `///<` уходит на новую
  строку, а вызывающие с собственным `\n` дают двойной перевод.
- **⚠ Значение в слот контейнера — единая точка решения тега:** элемент контейнерного литерала с ОТКРЫТЫМ
  элементным типом (`Elem = Any`) проходит через `CppTranspiler::emitValueForTarget` (как var-init/assign/arg/
  return/элемент `Dict`/`d [@]= v`); конкретный элемент получает точный trust-тег, элемент-носитель
  не переоборачивается (`emitAnyValue` guard). Ось унификации — «слот» (`std::vector`/`std::array`/`Dict`),
  НЕ «имя контейнера»; абстрактный `:Array` не трогается.
- **⚠ Цель-набор (variant) — значение эмитится подходящей АЛЬТЕРНАТИВОЙ:** `emitValueForTarget` при
  целе `Group::kTypeSets` направляет в `emitVariantAlternativeValue` — значение оборачивается в
  альтернативу набора (точное совпадение identity, иначе арифметическая ветка: `Int8` → `variant<double,…>`
  даёт `double(v)`). Тип значения — из проектора слотов ([backend.no-reanalysis], без повторного вывода). Это делает
  инициализатор авто-widened переменной корректным (`std::variant<…> x = int8_t(1)`); записи — `emplace<…>`
  (см. `expr_emit`). **⚠ То же в ПОЗИЦИИ АРГУМЕНТА вызова:** представление параметра (владелец — `optimize`)
  может быть набором (T2); аргумент эмитится через `emitValueForTarget`, а не `static_cast` к `std::variant`
  (такое приведение невалидно в C++) — см. `emitCastCallArgs`.
- **⚠ Порядок POD-проверок — порядок первого использования типа** (обход HIR = порядок объявлений):
  производные артефакты байт-стабильны и не зависят от индексной identity `TypeId` ([determinism.reproducibility]).
- **⚠ Идентичность объявлений в `DeclFacts` — `DeclId` ([identity.declaration-determinism]), не адрес узла:** синтетические узлы без id
  факт не регистрируют (для объявления реального модуля отсутствие id — `EXPECT`). Публикация заголовка —
  множество `DeclId` (alias-`TypeDecl` несёт собственный id, у типа с телом id принадлежит
  `ClassDecl`/`RecordDecl`). Вместе с C++-именем функции (`functionNames`) хранится её default-scope
  (`functionScopes`, `functionScopeOf`): namespace default-аксессора определяется при эмиссии объявления,
  на сайте вызова `::` не разбирается.
- **⚠ Переполнение (`-foverflow-check`, default ON):** классификацию решает СЕМАНТИКА
  (`Binary::m_overflowCheck`), кодоген читает и комбинирует с флагом. `+ - *` → лямбда с
  `__builtin_*_overflow`; `+= -= *=` → ternary-присваивание (без временных). Диапазон — тип ПРИЁМНИКА.
  Реакция — `throw std::overflow_error(...)` (сообщение несёт `formatMessage`),
  сообщение несёт `basename:line:`.
- **⚠ trap (диапазоны раскрытия макросов):** при МНОГОСТРОЧНОМ макросе call_range — ТОЛЬКО первому и
  последнему токенам, промежуточные invalid (НЕ в source-map), включая реальные аргументы (тело может
  переставлять их, begin > end). Одиночный макрос — call_range ВСЕМ токенам (иначе ломается source-map
  `print`). Подстановка `@$...` — КЛОНОМ токена (общий TermPtr ломал разрешение типов параметров).
- **⚠ trap (`@include`/`@link` на нативной функции):** нативные импорты/шаблон-типы НЕ эмитят C++-функцию
  (ранний return из `generateFuncDeclToFile`); `collectInclude`/`collectLinkLib` обязаны вызываться ДО этих
  return, иначе заголовок/`-l` молча теряются.
- **⚠ `@[include@]`/`@[link@]` namespace-области — активный стек эмиссии:** `ScopeIntegrationGuard` (RAII в
  `visit_ScopeBlock`) кладёт директивы области в `EmissionAccumulators::scopeIncludes/scopeLinkLibs`;
  `collectInclude`/`collectLinkLib` добавляют их к собственным атрибутам объявления. Один владелец факта —
  `ScopeBlock` (семантика читает его через `NamespaceScope`); стек только транспортирует, копии нет.
- **⚠ Вариант наследования эмитит `cppClassFrame`:** базы — `std::vector<CppBase>{name, access}`;
  печать `: <kw> Base` в порядке перечисления. Источник: Record — реестр (`BaseClass.access`),
  native/builtin — AST (`NativeBase`/`TypeBase.access`). Дефолт — Public для ВСЕХ типов;
  private/protected — только явным маркером (у builtin-реализаций с базисами `::` пишется явно).
- **⚠ Единая точка C++-имени — `cppName(const TypeReadModel&, trustName, CppEntityKind)`:** типы, функции и
  значения/статические члены квалифицируются namespace-путём через единый целевой кодек
  (`target/cpp_name_codec.hpp`; extension-namespace-сегмент `Class::` → `Class$`), поля — без namespace,
  операторы — `operator<sym>`, нативные — C++-имя объявления из `DeclCppFacts::cppNameOf` (владелец `target`)
  без декорирования, entry — сырое имя. Модуль в C++-имя НЕ входит (изоляция — области имён программиста,
  см. root MEMORY). `nameToCpp` получает ОДИН сегмент (EXPECT на `::`).
- **⚠ Имя сущности для `cppName` — от ОБЪЯВЛЕНИЯ, не от spelling ссылки:** `IdentName::text` может быть
  именем-алиасом, `resolvedDecl` — цель. Квалифицированный spelling не переписывается.
- **Две формы нативных функций:** импорт (`:= %cpp ...;` — внешний символ, C++-декларация не эмитится)
  vs экспорт (`@[export("name")@]` — trust-реализация под C/C++-именем). `@[link@]` — только на импорт.
- **⚠ `@[export@]` сам публикует символ (default-видимость):** при глобальном `-fvisibility=hidden`
  кодоген добавляет `[[gnu::visibility("default")]]` (функции/переменные), если явный `@[visibility@]`
  не задан; дублирование запрещено.
- **⚠ `@[export("name")@]` без `::` (Model B(b)) — C-ABI-символ через `asm`, реальное имя СОХРАНЯЕТСЯ:**
  C++-имя (source) НЕ переименовывается (внутренняя линковка — реальное имя); внешний символ `name`
  публикуется `asm`-меткой на ОБЪЯВЛЕНИИ (GCC/Clang запрещают `asm` на определении — кодоген эмитит
  прототип с полным `sig.trail`, incl. `noexcept`). Факт — `DeclCppFacts::cppAliasNameOf` (отдельно от
  `cppNameOf`); `projectHeader`/`propagateForwardNames` C++-плагина прокидывают cppName/alias на
  forward-узел (в т.ч. для одностраничного `.cppt`). Имя с `::` — обычный
  C++-linkage (rename). Несовместимые с C ABI типы — ошибка по умолчанию.
- **⚠ `@[export("a::b::c")@]` — ПОЛНОЕ C++-имя символа, открываются только НЕоткрытые сегменты:**
  `namespacesToOpenForFullName` (emit_common) вычитает уже открытые `OutputState::namespaceStack`
  (охватывающий `ns:: { ... }`), поэтому имя НЕ вкладывается само в себя. Недостижимое имя
  (открытый путь не префикс цели) — диагностика кодогена, не тихий неверный ABI. Тот же расчёт у
  функций и переменных.
- **Заголовки:** `@include("name")` эмитится ТОЛЬКО с объявлением. Для нативных типов-шаблонов — preprocIncludes
  (on-use); для простых алиасов `::=` этот путь НЕ работает (канонизация теряет инклуды).
- **⚠ Член/метод значения ссылки — только через разыменование + `.`:** кодоген всегда печатает
  `.member`; значение получают `*ref`/`*^ref` (в `semantic` разыменование ссылки — встроенный deref,
  приоритетнее пользовательского `*`) и затем `.`. Доступ к ссылке без явного разыменования (аналог
  `->` в C++) отсутствует; `b.field`/`b.method()` на shared/weak/unique/ptr — ДИАГНОСТИКА
  семантики (`SemanticReferenceMember`), а не `(b).field`.
  Postfix-цепочка после скобок (`(...).member`/`(...).m()`, один шаг) парсится (`factor: LPAREN logical
  RPAREN field`). Инициализация
  shared/unique из значения — единые фабрики по типу-владельцу `trust::ref_from_value<Owner>`;
  прямой конструктор `std`-видов из значения не используется.
- **⚠ Именованные блоки-метки** для break/continue — РУЧНЫМИ goto-метками в lowering, НЕ нативный C++26
  `break label` (clang++-22 не поддерживает). Имя метки печатается ЕДИНЫМ кодеком C++-имени
  (`utils::cppIdent`): небезопасное имя блока даёт валидную C++-метку (`u_`-hex / `ru_`-транслитерация;
  иначе — сырые UTF-8 байты).
- **⚠ trap (stack-check — инжекция из накопленного реестра объявлений):** на кодогенерации скоуп-стек
  сброшен; функция ищется по ИДЕНТИЧНОСТИ объявления в `CppEmitContext::m_declFacts.stackCheck` (заполняют
  DeclEmitter и сайт импорта для функций импортируемых модулей). Атрибутная вставка оборачивает callee в
  comma-выражение `(check(), call)`; `trust_stack_check*` перехватывает `handleStackCheckNative`.
  `@[stack_check(N)@]` семантика проверяет лишь на «цифры» — величину за пределами `long` кодоген НАСЫЩАЕТ.
- **⚠ trap (имя-зависимые таблицы кодогена — только по идентичности объявления):**
  `m_declFacts.stackCheck`/`functionNames`/`publishedByHeader` ключуются `DeclId` ([identity.declaration-determinism]; HIR-клон сохраняет id),
  а не trust-текстом: одноимённые объявления разных модулей и разных `ns::`
  одного модуля не коллизируют. Факты импортируемых модулей регистрирует САЙТ ИМПОРТА из экспорт-набора
  КАЖДОЙ части (без эмиссии). Текст `@[matcher("fn")@]`/`--stack-check-functions` — отдельный текстовый
  индекс: неоднозначный текст даёт диагностику, импортируемые функции в CLI-домене не адресуемы.
- **⚠ Два разных набора «опубликовано заголовком» — не путать:** `DeclFacts::publishedByHeader` —
  определения, которые `.cppt` НЕ повторяет (заполняет `configureModuleUnit`), и
  `DeclFacts::declaredByHeader` — всё объявленное заголовком, инвариант проверки тела и запрет повторной
  эмиссии default-аксессоров (заполняет `pipeline` на проходе заголовка и `.cppt` из `headerDeclIds`).
  Наборы и фазы разные, взаимной синхронизации нет.
- **⚠ Специализация горячего пути — ОДНО объявление эмитится N раз (source-map — первая единица):**
  `representation::RepresentationTable::specializationsOf(decl)` даёт единицы (наборы представлений
  многовариантных параметров); `generateFuncDeclToFile` эмитит их подряд под `ActiveSpecializationGuard`
  (представление параметра читается из единицы), а для i>0 подавляет маппинг (`MappingSuppressScope`):
  один trust-диапазон не может иметь две цели. HIR не клонируется; C++ различает перегрузки по параметрам.
  **⚠ Единицы специализации — факт ФУНКЦИИ:** хранятся один раз, оба узла функции (forward/определение)
  адресуются к каноническому (`specializationsOf(decl)`); представление параметра в единице — по ПОЗИЦИИ
  (`FuncDecl::m_params`), а базовое представление параметра пишется на каждый узел (у каждого свой `Parameter`);
  `ActiveSpecializationGuard` несёт и объявление — единица применяется только при эмиссии ЕГО параметров.
  **⚠ Цель приведения аргумента выводится из владельца.** Кодоген читает
  `specializationUnitOf(call)` → представление позиции в ВЫБРАННОЙ единице, иначе базовое
  `representationOf(параметр каллера)` (узел параметра — по `resolvedDecl` вызова), иначе
  материализованную семантикой цель `argumentCasts`. Ключ адресации сайта — вхождение вызова ([fact.no-ordinal-coupling]).
- **⚠ Документация членов record/класса эмитится в `emitCppClass`:** поля (`VarDecl`) — в буфер
  класса (`    /// …` перед полем, ` ///< …` после, на строке поля), методы — через
  `m_driver.emitLeadingDocumentation/emitTrailingDocumentation` вокруг `generateFuncDeclToFile`.
  Разбор `documentation` на ведущие/хвостовые группы — ЕДИНСТВЕННАЯ проекция `documentationLines`
  (`emit_common.hpp`); пустая строка группы не включается. Блочный `/**< ... */` — группа строк до `*/`.
- **⚠ `finally` эмитится локальным scope guard:** C++ не имеет `finally`, локальный класс не видит
  автоматические переменные, поэтому тело — capture-lambda `[&]`; имя guard уникально через
  `StmtEmitter::m_finallySeq` (не source-offset). Для `with`-finally лямбда объявляется ОДИН раз
  (до `try`), объект-страж — после биндингов (деструктор-очистка раньше деструкторов захватов), а в
  `catch` (отказ захвата, страж не создан) вызывается та же лямбда. Тело finally НЕЛЬЗЯ эмитить
  дважды: повторная эмиссия даёт mapStop-коллизию одного trustKey (ICE).
- **⚠ Накопители эмиссии пишутся только non-const путём:** `EmissionAccumulators` (`requiredIncludes`,
  `packageHeaders`, `usedTypes`, `structPodAsserts`) не `mutable`; регистрация — через
  неконстантные методы коллекторов ([fact.owner]: запись видна в типе, а не прячется за `const`).
- **⚠ trap (типы на кодогенерации — ТОЛЬКО из полей узла):** скоуп-стек сброшен; `findRegisteredType` — только
  для имён из атрибутов. Тип обязан доставлять семантика на узле (тип match-scrutinee — через
  `MatchStmt::m_tempDecl`).
- **⚠ untyped-`_` — конкретный тип по записям, НЕ std::any:** `x := _; x = <v>;` эмитит `int8_t c_x;`;
  `_` без записей/чтение до записи — уже Error в семантике; сброс `x = _;` НЕ эмитит запись.
  ⚠ Для `Optional<T>`-цели `_` — значение: `x = _;` → `std::nullopt`, `return _;` из Optional-функции → `return std::nullopt;`.
- **⚠ Квалификация ИНСТАНС-поля именем базы (`Base.field` из тела наследника, §4.7.1):** слева операнд-ИМЯ
  ТИПА (а не объект-выражение); кодоген печатает `(*this).<CppBase>::<field>` (у `Base` нет значения-объекта;
  `(Base).field` — невалидный C++). Вне метода — диагностика семантики (`SemanticBaseQualifiedFieldOutsideMember`);
  `member_emit::visit_MemberAccess`.
- **⚠ `@[comptime@]` на НЕ-constexpr-конструируемом типе (строка/нативный класс) — fail-closed диагностика семантики:**
  `std::basic_string` (и нативные типы) не constexpr-конструируемы, поэтому `@[comptime@]`-строка невыразима ни
  как `constexpr`, ни как `constinit`; диагностику выдаёт `representation_checks` (`SemanticComptimeStringConst`),
  кодоген не эмитит вторую проверку.
- **Record-типы — единый `emitRecordDecl`:** Struct vs Class код НЕ различает; `static_assert` тривиальности —
  только при `isStructType`. Struct-поля — БЕЗ инициализатора (NSDMI ломает POD); Class-поля — NSDMI из
  ЛЮБОГО значения по умолчанию (один путь `renderExprToString`, как default-аргумент функции; свёртки
  «только Int/Float» нет), `:= _` → без инициализатора. `!hasBody()` → incomplete `struct`, без полей/баз/assert.
  ⚠ C++-имя поля-типа — из РЕЕСТРА, не из текста; инстанциация шаблона — на типе БЕЗ ref-битов
  (`wrapRefKind` добавляет вид ссылки, иначе `std::shared_ptr<std::shared_ptr<...>>`).
  ⚠ Порядок/`MapperRange`/инициализатор/`visibility` — из AST-членов; типы и C++-имена полей — через
  аксессор формы реестра; связь «член AST ↔ поле формы» — по КЛЮЧУ `DeclId` ([fact.no-ordinal-coupling]); параллельные
  векторы/склейка по индексу запрещены ([fact.owner]/[fact.no-ordinal-coupling]).
- **⚠ ОДИН генератор C++-класса — `emitCppClass(CppClassSpec)`:** Record, обёртка нативного типа и
  генерируемый builtin-класс различаются ТОЛЬКО данными спеки (keyword/namespaces/bases/preamble/
  поля-из-реестра/members/trailer). Члены эмитятся ЕДИНЫМ обходом в ПОРЯДКЕ ОБЪЯВЛЕНИЯ (метод может
  стоять до поля): поле — из формы реестра по КЛЮЧУ (`DeclId` поля), метод — forward/header-guard/
  `generateFuncDeclToFile`. При смене `AstNodeBase::visibility` печатается секция
  `public:/protected:/private:` (`emitAccessSection`; спецификатор — с начала строки, `outputAtLineStart`).
  `out` сливается в вывод перед каждым методом —
  offsets source-map считаются от `outputBody(idx).size() − mapStackTop().outputBegin.offset()`.
  ⚠ offset имени для source-map выводится из фактически напечатанного текста-префикса: сигнатура функции —
  `prefix = <templateHeader><lead><ret> ` (name = `prefix.size()`, параметры — `+ name + 1 +` позиция в
  `paramsStr`); каркас класса/enum/variant — `cppClassFrame::nameOffset`; «extern »/«struct »/«using » —
  из того же текста, что эмитится.
  Вывод без маркеров не меняется (секция печатается только при смене уровня, старт — Public).
  ⚠ Тот же `cppClassFrame` печатает и Enum/Variant (их члены — не FuncDecl/VarDecl, поэтому общий только
  каркас `struct <name>[: base]`); рантайм-базис `trust::Enum<...>` — `CppBase.omitAccessKeyword` (без `public`).
- **Шаблон-классы:** методы INLINE внутри `struct`; активные типовые параметры — в `CppEmitContext`
  (`ActiveTemplateParamsGuard`, RAII — обязателен даже для record); конструктор — по `CallExpr::resultType`, else CTAD;
  POD-assert Struct-шаблона — только на инстанциации. ⚠ Шапка `template <...>` И критерий
  «объявление — шаблон» (функция/record/класс-обёртка) — ЕДИНЫЙ `cppTemplateParams(const
  std::optional<std::vector<AstNodePtr>>&)` из AST `m_templateParams`; шаблонность = НЕПУСТЫЕ
  `names` (НЕ `has_value`/`!empty()`: nullopt, пустой список и пустой/нулевой параметр-узел — не
  шаблон). Один критерий обязателен, иначе эмиссия шапки и out-of-line-проход расходятся (выбор
  «тело в заголовке»). Имена не манглируются (их видит `TypeNameResolver` при рендере `:T`).
  ⚠ Value-параметр (`<N:Int32>`) печатается как `int32_t N` (не `typename`): его C++-имя типа даёт
  резолвер `ValueTemplateTypeNameFn` (опциональный 2-й аргумент `cppTemplateParams`), передаваемый
  из `decl_func_emit` (`emitTypeNameForNode` парам-аннотации) — единый кодек trust→C++ имени, без
  собственной таблицы типов в helpers.
- **Параметр/возврат:** C++-тип параметра и возврата рендерятся ЕДИНЫМИ `resolveParamCppType`/
  `resolveReturnCppType` для функций И лямбд (аннотация → Void/None/Any/const/pack) — две политики
  расходились (лямбда молча подставляла Any). Плюс ЕДИНЫЕ хелперы: `splitCppName` (`ns::name`),
  `requiresCppLinkage`, `cppNamespaceOpen|Close`, `cppClassFrame` (каркас — Record/обёртка/Enum/Variant).
  ⚠ Объявление печатает ЛОКАЛЬНОЕ C++-имя из trust-текста (`cppDeclName`) либо из нативного C++-имени
  (`splitCppName`) — единый кодек C++-имени класса.
- **⚠ Лямбда-значение — отдельный `emitLambdaExpr`, НЕ `generateFuncDeclToFile`:** обычная лямбда — C++
  lambda-выражение (цель `std::function`); generic-лямбда эмитится ИМЕНОВАННЫМ closure-классом
  `struct __trust_lambda_<DeclId> { template<...> Ret operator()(...) }` (класс эмитится владельцем
  ДО сигнатуры, `auto` запрещён). Захват по значению — `[name]`, ссылочный — `[&name]`;
  value-захват даёт C++ `mutable`. Немедленный вызов `( lambda )(args)` — generic-путь `visit_CallExpr`.
  **⚠ Generic-лямбда** (`m_templateParams`): `<typename T, ...>` + `requires(...)`; захваты и
  default-аргументы не поддержаны семантикой.
- **⚠ Операторы:** explicit-dispatch печатает приведение операндов к ИНСТАНЦИРОВАННЫМ типам и вызов
  `operator…`; явные template-аргументы НЕ печатаются — вывод C++ детерминирован приведёнными типами.
- **⚠ Кодоген НЕ знает о многоточии:** семейство МАТЕРИАЛИЗУЕТ семантика — в AST готовый список;
  `visit_Filling`/`visit_Ellipsis` → FAULT.
- **⚠ Операторы — C++-имя `operator<sym>` — ЕДИНАЯ точка `cppName(name, CppEntityKind::kOperator)`/
  `CppEmitContext::operatorCppName`,** общая для кодогена и экспорта модуля; dunder-имя НИКОГДА не эмитится (`nameToCpp` к нему не применяется). `a[i]` с `_getitem_` →
  `(obj)[idx]`, не `.at()`. Оператор (любой набор, в т.ч. единственная сигнатура) — explicit вызов со `static_cast`
  операндов (единый кодоген для всех форм).
  **⚠ Факт «выбранный оператор» — единый `CallSelection` на узле (семантика ставит его ВСЕГДА,
  единственная сигнатура тоже)**: `callee` (`DeclId`), `effectiveSignature`, форма
  `axes.calleeKind=kOperator` (member/free — по `methodOwner`) → `emitBinaryOpRaw`/`emitIncDec`/call/index/deref выбирают форму по
  `isOperatorCall(selection.axes)` (единый explicit-dispatch); инфиксный C++-глиф для встроенной арифметики — `CppEmitContext::operatorCppGlyph`
  (целевой кодек `target`, [fact.owner]/[target.facts-owner]): второй таблицы trust-глиф→C++-глиф в кодогене нет. Для операторов без
  C++-аналога (`//`/`//=`) глиф пуст, а `operatorCppName` даёт dunder-имя (`trust::_floordiv_`); встроенные
  ветки `.~.`/`.>.` применяются только при `!isOperatorCall(selection.axes)`.
  **⚠ Нативный оператор — ИНФИКС:** ЛЮБОЙ операнд-нативный класс/шаблон (`isNativeClassType`/
  `isNativeTemplateType`) ЛИБО нативный свободный оператор (по `selection.callee` — `FuncDecl::isNativeImport()`) эмитится инфиксом
  (`operatorCppGlyph`) — C++-операторы std-типов СВОБОДНЫЕ, `(a).operator==(b)` невыразим. Нет C++-глифа
  (`//`, …) → диагностика (привязка `:= %fn`). `++`/`--` на нативном получателе — `++(x)`/`(x)++`.
  **⚠ `[]` — ЕДИНАЯ эмиссия `emitSubscriptAccess` по форме привязки ([target.facts-owner]):** форма берётся из
  `MethodDelegates::subscriptFormOf` (member-method → `(obj).at(args)`, subscript → `(obj)[args]`,
  call → `(obj)(args)`); веток по виду контейнера нет. Пользовательский `operator[]` (без привязки)
  → подписочная форма по умолчанию. Встроенные Array/строка привязаны к `at` (bounds-check).
  ⚠ Нативный тип с сырым `operator[]` (kSubscript, без `@[inbounds@]`) — предупреждение `-Windex-unchecked` (default on).
  Свободные операторы ЭКСПОРТИРУЮТСЯ в интерфейс модуля.
- **Пользовательские `*`, `++`, `--`:** при user-типе эмитятся как `++obj`/`obj++` без `+= 1` и overflow;
  postfix dummy-параметр объявляется `operator++(int)`.
- **⚠ C++-defaults:** рендерятся в строку через временный output с подавленным mapping. В `m_inDefaultArg`
  overflow-проверки ОТКЛЮЧЕНЫ: default — не тело функции, lambda-обёртки с захватом недопустимы. Тот же путь
  (`renderExprToString`, НЕ `emitExpr`) — у default-аргумента лямбды (`emitLambdaExpr`).
  **⚠ Default-выражение эмитится ТОЛЬКО в аксессор объявления:** C++-default = `<accessor>()`, аксессор —
  `inline` (free) / `static` (метод) в области объявления; имя — единый кодек `defaultAccessorName(DeclId,slot)`.
  C++ default-аргумент эмитится только у параметра, у которого ВСЕ следующие параметры тоже имеют
  C++-default (зависимый default его не имеет и обрывает цепочку слева — иначе `f(int b=…, int c)` невалиден).
  Зависимый default (`Parameter::defaultParamRefs` непуст) получает параметризованный аксессор (значения
  предыдущих параметров в порядке слотов); C++-default-аргумент для него НЕ эмитится (C++ запрещает ссылку
  на параметры). Явные аргументы-зависимости материализуются lambda-IIFE (`emitMaterializedBoundDeps`) —
  вычисление ровно один раз для CallExpr, методов, `:T(...)` (DictLiteralNode) и `[]` (Binary); **⚠ слоты
  default, от которых зависят другие default, также материализуются** локальными `__def*` (override ключ —
  узел default-выражения), поэтому цепочка default→default вычисляется однократно. Подстановка имени вместо
  узла — централизованно в `CppTranspiler::emitExpr` (`ExprEmitter::emitSubstitutedExpr`), поэтому все виды
  приведения (`Any`/`TypeSet`/shared/native) работают без частных веток. Захват вывода и override-контекста
  — RAII; родительские overrides сохраняются во вложенных обёртках. Эмиссия подставленного default и
  приведений — единый `BoundArgumentSite`/`emitBoundDefaultSlot`/`emitCastBoundValue` для CallExpr,
  методов, `:T(...)` и `[]`. Члены native-интерфейсов и native-импортов эмитят аксессоры свободными
  inline-функциями глобально (`Decl::m_nativeInterfaceMember`/`isNativeImport`), вызов на сайте — без
  `scope::`; native-импорт с квалифицированным C++-именем namespace не открывает.
  Подставленный в вызове default эмитится вызовом аксессора (`scope::name<T...>()`), а не текстом выражения
  (межмодульная корректность: выражение компилируется в контексте объявления).
  Forward-объявление с defaults запоминается (`m_declFacts.forwardFunctionDefaults`) по C++-имени,
  определение повторный default не эмитит. ⚠ Ключ — ИМЯ, не идентичность: это отношение ДВУХ разных
  объявлений (forward и определение), у которых нет общего узла.
- **⚠ Тип аннотации — `std::optional`:** `emitTypeNameForNode` возвращает `nullopt`, когда имени нет
  (нет аннотации) либо аннотация невыразима; во втором случае диагностика выдана, и «нет имени» от ошибки
  отличает именно она — пустая строка имени не означает ([diag.fail-closed]).
- **⚠ Невалидный параметр/оператор доступа — ICE, не подстановка:** параметр функции, не являющийся
  `ElementMember`, и доступ к элементу словаря без ключа/индекса — `FAULT` (молчаливые `Any`/`.at(0)` запрещены).
- **⚠ Одна единица на транспилятор:** транзиентные `DeclFacts`/аккумуляторы живут до конца эмиссии, поэтому
  повторный `generateToFile`/`generateHeaderToFile` тем же объектом — `EXPECT`-ICE (новый артефакт — новый
  `CppTranspiler`).
- **⚠ Подстановка имени функции значением возврата — только `ResultGuard`:** ручная запись `m_result`
  запрещена (второй путь мутации состояния эмиссии; RAII восстанавливает внешнюю привязку).
- **⚠ `:Int32(:Enum-значение)` (явная конверсия):** целочисленный `:Enum` — CPlain (обычный C++ enum),
  идёт generic-путём `checked_cast`; `Wrapped` (нецелый тип значений, `trust::Enum`) НЕ имеет
  conversion-оператора → `static_cast<T>(x.value)` (публичное поле `.value`). Владелец — `emitTypedConstruction`
  (single-value cast, TL-1015).
- **⚠ Mem-initializer-list принадлежит ОПРЕДЕЛЕНИЮ конструктора:** `sig.trail` получает
  `: Base(args)` только при `func_node.hasBody() && !m_mode.forwardDeclOnly` (в `BodyEmitInHeaderGuard`
  `forwardDeclOnly=false`). В `.hppt`-объявлении (forwardDeclOnly) инициализатор базы не эмитится:
  `B(int32_t v) : A(v);` — невалидный C++.
- **⚠ Символьные enum-константы в C++:** `match` по CPlain-`:Enum` — `switch (tmp)` по значению enum
  (case-метки `Enum::MEMBER`); `Wrapped` (нецелый тип значений) switch не использует (fallback if/else).
  Рефлексия `value_of` по перечислителю enum: `Literal::enumValueOrigin*` → `visit_IntLiteral` печатает
  `<Enum>::<MEMBER>` для CPlain; у `Wrapped` (нецелый тип) — числовой литерал.
- **⚠ Единый генератор `:Enum` — `buildEnumDecl`/`emitEnumDecl` (`type_decl_emit.cpp`):** представление —
  `enumRepresentationOf` (`CPlain` — `enum TAG : underlying`; `Wrapped` — `struct : trust::Enum`).
  CPlain: `attributePrefix` после `enum ` (перед именем), атрибуты членов ПОСЛЕ имени перечислителя
  (`cppEnumMemberAttrPrefix`: только enumerator-применимые; `section`/`used` не печатаются); данные —
  ОДНА таблица `trust::EnumMember<underlying> kMembers[N]` (top-level в `<Tag>$`; nested —
  `static inline constexpr <Enum>_members`); `count`/`fromName`/`fromValue`/`printData` — однострочные
  обёртки, делегирующие в рантайм `trust::enumFromName/enumFromValue/enumNameOf/enumCount`
  (`@trust/enum.hpp`; логика поиска/сравнения/печати — ОДИН раз там, без per-member дублирования);
  ADL `printData` рядом с enum (вложенный — hidden friend владельца). Плюмбинг вызовов — `cEnumHelperCpp`/
  `isNestedTypeInOwner`/`isEnumHelperMethodName` (`emit_common.hpp`); interception по `DeclCppFacts`-имени
  синтетического метода (`declNodes().find == nullptr`) в `member_emit`/`expr_call_emit`
  (qualified-static, dot, explicit-instance). `Wrapped` — `struct : trust::Enum` + kMembers/out-of-class
  определения внутри того же `buildEnumDecl`.
- **⚠ Члены Enum/Variant:** единый `enumVariantElements` (имя члена — проекцией `enumVariantMemberName`
  из `ast/nodes/expr_nodes.hpp`: у БЕЗНАРНОГО члена `HIGH` имя лежит в значении-Ident, и значение
  обнуляется — `dictElements` для Enum/Variant непригоден), сверяется с реестром через `EXPECT`; связь
  «член реестра ↔ элемент AST» — единая сверка `enumVariantRegistryOrder` (порядок членов реестра, поиск
  элемента по ИМЕНИ через `dictElementByName`), НЕ по индексу двух контейнеров ([fact.no-ordinal-coupling]); декларация члена —
  единый `emitStaticConstMember`, out-of-class определение — единый `appendStaticConstDefinition`, разбор
  значения-узла (литеральность/диагностика) — единый `resolveEnumVariantMemberValue`.
  Значения Enum — из реестра (автоинкремент — семантика), Variant — из
  AST-литерала (реестр хранит только тип); имя — ВСЕГДА из реестра. POD-assert — `podAssertText` (общий с
  инстанциациями Struct-шаблонов); отказ рендера C++-имени инстанциации — ДИАГНОСТИКА (не тихий пропуск
  проверки, [target.executability]).
- **⚠ Печать языковых типов — ADL-точка `printData`, БЕЗ per-type `std::formatter`:**
  аргументы печати (`@print`/`eprint` → `trust::_print_`, формат-вызов `"{…}"(…)` → вызов выбранной функции
  форматирования, контракты) понижаются на САЙТЕ вызова: кодоген оборачивает каждый ЗНАЧЕНИЕ-аргумент
  `trust::printArg(v)` (`emitPrintArg`/`emitPrintCallArgs` для `kTrustPrint`/`kTrustPrintErr`,
  `emitCallArgValues` по факту `Callable::argumentLowering = kPrintFormatArgs` — arg0 формат-строка как есть;
  `contract_emit`;
  форматная строка не оборачивается). `printArg` (constrained-перегрузка по концепту `HasPrintData` = ADL
  `printData(value)`) отдаёт текстовую форму языкового типа и проходит скаляры/нативные типы (строка/Tensor/
  BigInteger/Rational/Range/Outcome*/Dict/Any/Nominal) НЕИЗМЕННЫМИ — их печатает существующий `std::formatter`.
  View-типы (`std::span<Byte>` — hex, прочие `std::span<Elem>` — список) имеют свои
  перегрузки `printArg` в том же заголовке (без `std::formatter` для view).
  `printData` языкового типа — ADL hidden friend рантайм-базиса (`trust::Enum`/`trust::Variant`): имя по
  `kMembers[ordinal]`/`kMemberNames[index()]`. C++-ИМЯ типа в печати НЕ участвует (снята зависимость от
  nested-name-specifier), поэтому механизм применим и к вложенному типу; per-type `std::formatter` для
  enum/variant не генерируется. Заголовок `@trust/print_arg.hpp` — on-use.
- **⚠ Печать ЗАПИСИ — ИНЛАЙН в точке печати, БЕЗ члена класса:**
  `emitPrintArg` для ЗНАЧЕНИЯ-записи (`isRecordType`) рендерит ПУБЛИЧНЫЕ поля по статической рефлексии
  (`fieldsOf`) прямо в точке печати (`([&]{ const auto& v=(expr); return std::string("{f=...}"); }())`,
  рекурсия по вложенным записям). ПРИВАТНЫЕ поля недоступны в рантайме → `_` + ПРЕДУПРЕЖДЕНИЕ
  `DiagId::RecordPrivateFields`. Если у записи есть ПУБЛИЧНЫЙ метод `_data_()` (dunder, модуль reflection,
  объявляется как `Bool`) — используется ОН (может включать приватные). Тело класса автоматически НЕ меняется.
  **КОНТЕЙНЕР ЗАПИСЕЙ** (`Array<Rec>`/`Vector<Rec>`/`Optional<Rec>`) рендерится тем же инлайн-рендером
  (`emitRecordContainerPrintValue`; детекция элемента — `isArrayType`+`arrayElementType` / `Optional`+`args[0]`);
  нативный range-форматтер неприменим (нет `std::formatter<запись>`).
- **⚠ Вызов: `CallResolution::boundArguments` приоритетнее `m_args`;** его эмитят `emitCallArgs`/`emitCastCallArgs`.
  Область default-аксессора выводится единой формулой из фактов выбора (`callDefaultScope`): оператор —
  `decltype` операнда; конструкция — тип-владелец (`resultType` либо материализованный тип-имя callee);
  member-форма — `methodOwner`; свободная/расширение — `DeclFacts::functionScopeOf(selection.callee)`.
  Fallback-деривация владельца/области из текста callee и `resolvedStaticOwner` запрещена ([call.single-entity-and-axes]).
  Native-объявления C++-defaults не получают, но их default-аксессоры эмитятся (глобальные inline для членов
  native-интерфейса). Именованная агрегатная конструкция (агрегатная ось `isAggregateInitCall(selection.axes)` + `boundArguments`) эмитится
  designated initializer'ами `Type{.field = value}` в порядке полей.
- **⚠ Приведения аргументов/операндов НЕ пересчитываются из сигнатуры:** читаются `CallResolution::argumentCasts`/
  `CallResolution::argumentCasts` (материализованы семантикой). Для Binary слоты заполняются и на пути
  `emitOperatorDispatch`, и для `ArrayAccess` (единственный владелец целей приведения индексов —
  `n.callResolution.argumentCasts()`). INVALID в слоте CallExpr/Binary = без приведения.
- **⚠ C++-имя функции/метода = trust-имя** (identity-суффикс — внутренний факт модульной идентичности
  в `DeclCppFacts`, в C++ не печатается). Перегрузки различает C++-ABI; выбор фиксируют приведения
  аргументов к объявленным типам — `emitCallArgsWithCasts`/`emitCastCallArgs` по `argumentCasts` (заполняется
  и для методов: `method_call_typer` ставит `CallExpr::selection.effectiveSignature`). Нативный generic-import —
  на C++ deduction. Операторы/entry/нативные имена не манглируются.
- **⚠ Номинал `::=` → `using N = trust::Nominal<struct N_tag, Base>;`** (`@trust/nominal.hpp`): отдельный
  C++-тип (иначе перегрузки по номиналу дали бы одну C++-сигнатуру). `Base` — базовый тип после раскрытия
  цепочки номиналов (`TypeStore::baseTypeOf`); `::-` (синоним) ничего не эмитит.
- **⚠ Статический член нативного класса — проекция ВЛАДЕЛЬЦА, не декорирование trust-имени:** факт `m_nativeOwner`
  материализует семантика; кодоген печатает `<C++-имя владельца>::<member>` и подтягивает его `@[include@]`
  on-use. Один путь для плоской ссылки через `using`, вызванной статики и `Cls.field`. У generic-статического
  члена семантика выводит типовые аргументы (`CallResolution::templateArguments`) — кодоген печатает их явно
  (`<Owner>::<member><F, T...>(...)`) общим блоком типовых аргументов вызова.
- **⚠ Статические ДАННЫЕ record/class:** объявление `static <type> <name>;` в теле (единый `emitCppClass`),
  определение `<Owner>::<member> = init;` — `emitNativeStaticDataMembers` в `.cppt` (record: через
  `emitRecordDecl` либо `emitPublishedRecordMembers`; нативный алиас: `emitNativeClassWrapper` либо
  `emitPublishedRecordMembers`). Тип — `VarDecl::inferredType` (материализован семантикой; отсутствие — ICE);
  имя — проекция владельца ([target.facts-owner]/[antipatterns.forbidden]). Шаблонный статик — определение-шаблон (`template<...>` +
  владелец `<T>`, под `ActiveTemplateParamsGuard`); ссылочный — отвергает семантика.
  Тип-уровневый доступ `Type.MEMBER` к статическому члену (семантика помечает `LeftIdent::resolvedStaticOwner`)
  эмитит `<Cpp>::<member>`; квалификация поля именем базы (`Base.field` из тела наследника, без
  `resolvedStaticOwner`) — `(*this).Base::field` (кодоген не ищет статику в `MethodTable`).

- **⚠ Реализация builtin ГЕНЕРИРУЕТ класс,** если объявлены БАЗИСЫ (`Name = %cpp, %base {...}`) либо есть член с
  телом (`analysis::builtinImplGeneratesCppClass`): `%member`-привязки объявлений НЕ эмитятся, C++-имя
  (`trust::X`) задаёт namespace, include типа — заголовок модуля-владельца, out-of-line тела — в его
  `.cppt`, forward-декларации — отдельный проход заголовка. **⚠ Собственные ПОЛЯ такой класс не
  объявляет** (состояние — из нативных базисов): поле в теле → `FAULT` в `emitNativeClassWrapper`
  (типы полей `emitCppClass` берёт из реестра, у обёртки их нет).

- **Диагностика кодогена объявляется здесь:** `TRANSPILER_DIAG_LIST` задаёт `trust::transpiler::DiagId::Codegen`
  (опция `-Wtranspiler-codegen`), id принадлежит владельцу ([diag.single-model]). Нарушения контракта lowering
  (нет временной, нет типа арифметики) — ICE (`FAULT_ID("transpiler.*")`), не диагностика.

- **⚠ `stackCheckExpr` — `std::optional<std::string>`:** `nullopt` = нет защиты (не защищённая функция
  либо режим off); пустая строка сентинелом не является ([diag.fail-closed]). Форма обёртки `(check(), call)` — ОДНА на
  все пути вызова: `StackGuardScope` (RAII, `expr_call_emit.cpp`); вызовы конструкторов — член
  `ExprEmitter::emitGuardedCall`. Ручных пар скобок guard в ветках нет (ранний `return` не рвёт обёртку).
- **⚠ `DeclFacts::functionNames` — ТРАНЗИЕНТНАЯ проекция прогона эмиссии** (объявлено §4): потребитель —
  только предупреждение `-Wstack-check-fn-symbol`; вторым владельцем C++-имени не является (владельцы —
  `target::DeclCppFacts` для нативных привязок, кодек `cppName` для языковых имён). Живёт одну единицу
  эмиссии; повторный `generate*` — ICE ([transpiler.read-only-accessors]).

- **⚠ Предикат «алиас/обёртка» нативного класа — проекция факта типа, НЕ пересчисление:** въ ходя
  `emitNativeClassWrapper` сравнивает нативное C++-имя (`cppNameOf` объявления) с C++-имянем
  зарегестрированного типа (`declaredCppName(clsId)`); совпадение — алиас (клас НЕ эмитится). Решение
  «обёртка/алиас» — владелец АНАЛИЗАТОР (`semantic/decl`); втораво пересчёта в кодегене НЕТ.

- **⚠ Вложенный тип в теле класса (`:Type ::= …;`): ИСТИННОЕ вложение C++.** Определение
  типа эмитится ВНУТРЬ тела владельца (`struct Owner { … };`, hoist — ПОЛНЫЙ тип виден
  полям/возвратам независимо от порядка), адрес — `Owner::Type` как в Truth, так и в C++;
  out-of-class определения членов — ПОСЛЕ владельца. Поддержаны ВСЕ виды (`:Enum`/`:Variant`,
  record/класс, алиас `::=`/`::-`). Определения `:Enum`/`:Variant` строят ЕДИНЫЕ
  `buildEnumDecl`/`buildVariantStruct` через `CppDefName`; вложенный record/класс —
  `buildNestedRecord` (тело собирается в буфер `beginOutputCapture(target,sink)` — захват ТОЛЬКО целевого
  файла, временные файлы `renderExprToString` не перехватываются). Алиас — `using`
  (`::=` → `trust::Nominal`; `::-` → второе имя). Методы вложенного record выносятся out-of-line
  (`Owner::Inner::m`) только вне C++-шаблона (`spec.recordIsTemplate = outerIsTemplate` держит тела inline
  внутри шаблона). Печать вложенного типа — общим механизмом `trust::printArg`.
  **Владелец-ШАБЛОН** (`Box<T>::Type`): `name.qualified = qualifiedCppName(owner)<args>` + `::Type`;
  out-of-class член-определения получают `template <...>`-шапку владельца (`prefixEachLine` для
  однострочных const-определений). Конструирование альтернативы варианта эмитится `<V>::template make<I>`
  (дизамбигуация dependent-имени). Ограничения: вложенный record со своим списком типовых параметров —
  диагностика кодогена; адресация `Box<Int32>::Kind.B` снаружи — «undefined name» в СЕМАНТИКЕ (фронтенд).

- **⚠ Члены-РАСШИРЕНИЯ нативного алиаса — свободная функция:** делегат со `::` (`%trust::fn`) эмитится
  `<fn>((obj), args)` (не метод объекта) — `member_emit::freeForm`; форма выводится из spelling'а.
  Делегаты членов native-ШАБЛОНА ищутся и на абстрактном шаблоне (`nativeTemplateOwner`).
- **⚠ Логическая конверсия нативного типа — `static_cast<bool>`:** `LogicalConversion::UserConversion`
  при нативном классе/шаблоне эмитит `!static_cast<bool>(x)` (реальный `operator bool`), а `.Bool()`
  — только для trust-типов.

- **⚠ Forward-узел метода, завершённый определением (`FuncDecl::isForwardCompletedByDefinition`) — НЕ эмитится:**
  и `emitCppClass`, и `emitOutOfLineMethods` пропускают его; эмитится только определение.
- **⚠ Вложенные контейнерные литералы эмитятся рекурсивно:** `isMultiDimArray` — только `dims.size()>1`
  (многомерная ФИКСИРОВАННАЯ аннотация); `Vector<Vector<T>>`/`Array<Array<T,N>,M>` — валидные C++-
  типы/литералы (`std::vector<std::vector<...>>{...}`), не блокируются.

## Decisions

- **`auto` у служебных временных — ОСОЗНАННО, не fallback:** он буквально повторяет C++-дедукцию (снимает
  top-level cv/ref). Ручной тип обязан воспроизвести её.

- **⚠ Runtime-дескрипторы типов — кодоген:** `type_decl_emit` для конкретных номинальных record/class
  эмитит `trust::RuntimeTypeInfo`/`RuntimeMethodInfo` (методы, без полей) + `RuntimeTypeRegistration`;
  заголовок `@trust/type_info.hpp`. В реализации — `static`, в header-pass публикуемых типов — `inline`
  (интерфейс модуля пригоден для клиента). Реализация эмитит части строго по `RuntimeMetadataNeed`
  (descriptor/methods/names), header-pass — по включённым capability-флагам. Имя — каноническое
  namespace-qualified (file-private — с module-квалификацией). Один эмиттер условия проверки —
  `CppTranspiler::emitTypeCheckPlan` (выражения и `match`).
- **⚠ Биндинг-ветка `match`: `emitTypeCheckPlanBinding` (главный `emit` проверки) + `MatchNarrowForm`:**
  одно условие объявляет типизированный указатель (уникальное имя `__trust_matchN` на ветку), тело
  получает биндинг через `afterOpen`; const/не-const ссылки — по `VarDecl::inferredType.isConst()`;
  `ptr` → null-safe `dynamic_cast` (`pointerTypeMatches`/условие), `shared` → `trust::shared_downcast`
  (привязка — `std::shared_ptr<Derived>`; C++-имя владельца — `TypeNameResolver::refWrapperName`), вариант — `std::get_if`. Режимы плана `kDynamicPtr`/`kDynamicShared`
  выбирает семантика (`sourceRef`), кодоген только печатает. Синхронизированная (guarded) `shared`
  в runtime-проверке `~` и match-биндинге — fail-closed диагностика семантики до кодогена.

- **⚠ Стандартные/GNU-атрибуты объявлений — ЕДИНЫЙ владелец спеллинга (`emit_common.hpp`):**
  ISO-атрибуты печатаются `[[...]]` (`nodiscard`/`deprecated` с reason через `escapeCppString`,
  `noreturn`), GNU-набор — `[[gnu::...]]`. `cppFuncAttrPrefix`/`cppVarAttrPrefix`/`cppFieldAttrPrefix`/
  `cppParamAttrPrefix`/`cppTypeAttrPrefix`/`cppTypeAliasAttrPrefix`/`cppMemberAttrPrefix` — единственные
  строители; `cppTrailingAttrSuffix` даёт `[[gnu::unused]]` после имени декларатора (поля/параметры —
  clang требует эту позицию); `cppMemberDefinitionAttrPrefix` — `[[gnu::used]]` только на out-of-class
  определении члена `:Variant`/`Wrapped-:Enum`. **⚠ `[[noreturn]]` — часть `cppFuncAttrPrefix`** (стандартный
  атрибут стоит ДО decl-specifiers: `[[noreturn]] virtual …`; `virtual [[noreturn]]` отвергается clang/g++).
  **⚠ `func_const` сильнее `func_pure`: печатается только один GNU-атрибут** (пара
  `const`+`pure` конфликтует в g++/clang под `-Werror`). **⚠ `^`/`const` на методе — завершающий
  C++ `const`** (перед `noexcept`/`override`; ctor/dtor отвергает семантика). **Атрибуты типа ставятся ПОСЛЕ ключевого слова**
  (`struct [[nodiscard]] Name`): префиксная форма `[[nodiscard]] struct` отвергается clang;
  `cppClassFrame` принимает готовый префикс. Атрибуты номинального `::=`-алиаса — `using Name
  [[deprecated]] = ...`. **Атрибуты переменной — ПЕРЕД decl-specifiers** (`[[...]] extern const T`
  валиден; `extern [[...]]` — нет). Неприменимый к носителю атрибут отвергает семантика
  (`semantic/decl/attr_applicability`), кодоген лишь EXPECT-ит аргументы.

- **Виртуальная база** — `CppBase::isVirtual` (источник — `BaseClass::isVirtual`/`TypeBase::isVirtual`):
  `cppClassFrame` печатает `virtual public Base` (перед спецификатором доступа).

- **[representation.operation-catalog]: C++-столбец операций представления — `target/representation_ops.hpp`:** ключ —
  `RepresentationOperation` нейтрального каталога `analysis/representation_operations.hpp` (второго перечня
  операций нет), per-operation запись; значения — целевые факты `CppFeature`/`RuntimeSymbolId`. Недостающая
  запись столбца — `FAULT`; `ref_emit` проверяет поддержку операции deref через `EXPECT`.

- **⚠ Адрес функции — `&name<targs>`:** `RefMakeExpr::kFunctionPointer` печатает C++-имя объявления и шаблонные аргументы: явный AST-список (`m_explicitTemplateArgs`, value-аргументы — выражения) либо выведенные `templateArguments` (единый `emitTemplateTypeArgList`, общий с `CallExpr`; `emitExplicitTemplateArgList` общий с явным вызовом `:f<...>(...)`). Операнд после семантики — всегда `IdentName` с `resolvedDecl`.
- **⚠ Декларатор указателя/ссылки на функцию в объявлении переменной:** абстрактный `Ret(*)(Args)` нельзя печатать как `Тип имя` — имя вставляется внутрь декларатора (`Ret(*name)(Args)`), см. `placeDeclaratorName` (`decl_var_emit.cpp`); выбор «внутрь/после» — структурный предикат `isFunctionPointerDeclaratorType` (`types/call/function_type_match.hpp`), не сканирование строки (вложенный `Ret(*)(Args)` в шаблонном аргументе — не декларатор). Смещение имени учитывается в source-map.

## Relations

- `transpiler/type` (C++-имена типов, include/link), `transpiler/module` (заголовки модулей), `ast` (узлы),
  `analysis/runtime_checks.hpp`, `types` (реестр/identity), `package` (`@include`/`@link`).
