# MEMORY.md

> scope: include/semantic/decl
> role: persistent-memory
> last_reviewed: 2026-12-05
> review_period: 30

## Architecture

Анализаторы объявлений: `DeclAnalyzer` — фасад, делегирует `VarDeclAnalyzer`/`FuncDeclAnalyzer`/
`DestructureAnalyzer`; type-объявления разделены по зонам ответственности: `type_decl_analyzer`
(новый тип/алиас/native-реализация), `enum_decl_analyzer`, `variant_decl_analyzer`,
`record_decl_analyzer`, `class_decl_analyzer`. Общие правила объявления — `type_declaration`
(`bindTypeName`, `completeForwardTypeName`, `registerMethodSignature`, `resolveBaseTypeRef`,
`checkDeclarationExportVisibility` — единая экспорт-проверка объявления любого вида). Проверки
сигнатуры — `func_signature_check` (`validate*` — fatal, `check*` — report-only); порядок вызовов —
`analyzeFuncDecl`. Дополнительно: `exported_signature_check`, `type_completeness`.

## Facts and invariants

- **⚠ Ввод имени типа — ОДИН путь (`type_declaration`):** `bindTypeName` (новый тип: `declare` →
  `Duplicate`/`AlreadyRegistered`, hooks только на `Inserted`) и `completeForwardTypeName` (record:
  тот же TypeId завершает forward, чужое объявление того же spelling — не дубль, другой TypeId — ошибка;
  hooks при завершении НЕ уведомляются). Конструкторы типов дают только своё payload; второго пути
  регистрации имени/хуков нет (R1/R2).
- **⚠ Метод и база — единые точки:** `registerMethodSignature` (дубль по параметрам → диагностика, иначе
  `addMethod`, вид — параметром `what`) и `resolveBaseTypeRef` (снятие `:` + резолв + `unknown base type`);
  record и native class используют только эти точки.
- **⚠ Тела-less свободный оператор над НАТИВНЫМ типом → нативный импорт:** `analyzeFuncDecl` (после
  `validateFreeOperatorOperand`) помечает его `m_bindsNativeCpp` (критерий — `freeOperatorHasNativeOperand`:
  нативный класс/шаблон среди параметров). Кодоген тогда НЕ эмитит ни реализацию, ни делегатор; результат
  несёт `ResolvedUserOperator::native`, вызов — ИНФИКС (C++-символ задаёт C++). Операторы объявляются на
  ВЕРХНЕМ уровне модуля типа (namespace-блок дал бы `ns::_eq_` — не находится потребителем).
- **⚠ Типовые параметры native-шаблона — РАЗЛИЧИМЫЕ named (по индексу):** `class_decl_analyzer`
  регистрирует каждый параметр `getOrCreateTemplateParamType(name, owner=cls, index)` (несколько параметров
  не сливаются в один абстрактный `TemplateParam`). Встроенные контейнеры используют sentinel `TemplateParam`.
  Без различения `instantiateNativeTemplateMethod` не смог бы подставить второй аргумент.
  Module isolation (`validateFreeOperatorOperand`) для инстанса native-шаблона читает модуль АБСТРАКТНОГО
  шаблона (`nativeTemplateOwner`) — инстанс модуля не несёт.

- **⚠ Атрибут объявления типа с именем-с-':' ставится ПОСЛЕ двоеточия** (`: @[coroutine] Point ::= ...`,
  `: @[awaitable] Alias ::- T;`): продукция `type_class: COLON attr name_no_attr` привязывает атрибут к
  имя-терму слева (канонический носитель). ПРЕФИКСНАЯ форма `@[coroutine] :Point ...` — синтаксическая
  ошибка (атрибут-префикс относится к оператору, а не к типу). Асинхронные метки выразимы на объявлении
  нативного типа (`Name ::= %cpp`), на «:Name»-объявлении (после двоеточия) и на функции; на record/enum/
  variant/алиасе метка не имеет реализации — явная диагностика (`semantic/decl/type_attr_check.hpp`).
- **⚠ Экспортируемая сигнатура не содержит file-private типов:** `exported_signature_check` обходит граф типа
  (`forEachTypeChild` + базы) и даёт error при объявлении.
- **⚠ Полнота «по значению» (`type_completeness`):** неполнота = ВИДИМЫЙ forward из ДРУГОГО файла (видимая
  декларация из экспорт-набора), а НЕ `isCompleteType` реестра; в файле владельца forward до определения
  допустим; `unique` к неполному — ошибка. Определение за forward'ом интерфейса помечено
  `isExportImplementation` и в экспортную поверхность НЕ входит. **Cross-file — по МЕСТУ ДИАГНОСТИКИ (`range`),
  а не по узлу аннотации:** при опущенной аннотации узел типа принадлежит callee, поэтому вывод
  (`h := make();`) проверяется по возвращаемому типу callee; узел-маркер `&!`/`&*` разворачивается до имени.
- **⚠ Record-типы (Struct/Class) — единый анализ:** `:Struct` → POD, `:Class`/пользовательский → классы.
  **Базой `:Class` может быть и НАТИВНЫЙ класс/шаблон-класс** (`:Derived ::= :NativeBase{}` → C++
  `struct Derived : public NativeBase`) — разрешает расширять нативный базовый класс (абстрактная задача
  потока: слоты `@[virtual] run`/`on_error` вызываются нативной базой по стабильному C++-имени).
  **Базы record/class хранятся отдельным полем дескриптора, НЕ `baseType`** (см.
  `types/registry/MEMORY.md`): иначе `getDesugaredTypeId()` схлопнул бы производный в базовый. Struct не наследует — ошибка. Forward `:= ...` для поля — ошибка; Struct default
  ЗАПРЕЩЁН (NSDMI), только `:= _`. **⚠ POD-предикат поля — ЧАСТИЧНЫЙ (`decl/pod_predicate.hpp`, R4/R13):**
  семантика отвергает только ЗАВЕДОМО не-POD поля (класс-инстанс, ссылки-обёртки/ссылки, строки, `Any`,
  изменяемый массив); неизвестные/нативные типы остаются вердикту C++ `static_assert` (R4 — layout не
  моделируется). Шаблон-классы: класс-скоуп до резолва баз; конструктор `Box(...)` — по
  типу-цели. `@[virtual]`/`@[override]` — реализованы: `virtual`-метод (тело опционально; без тела →
  C++ `= 0`), `override` проверяется против виртуального метода базы (`CallableSignature::isVirtual`).
  Конструктор — член с именем КЛАССА, деструктор — `~Имя` (маркер `~` восстанавливается в `FuncDecl`;
  оба эмитятся как C++ ctor/dtor без типа возврата/суффикса).
- **⚠ Нативный класс импортируется `::-` (`X ::- %std::...{...};`); `::=` создаёт НОВЫЙ номинальный**
  **класс и предупреждает `-Wnative-import-alias`.** Оба варианта — узел `ClassDecl`, обработка —
  единый путь `analyzeNativeClassDecl` (`analyzeClassDecl` + материализация имени `left`); узел-ребёнок в
  `analyzeNode` — no-op (иначе двойная регистрация). Методы/поля — через `addMethod`; **поле без типа или
  не-найденное — ERROR, НЕ `Any`.** Члены: статический — имя с `::`, экземплярный — без. Шаблонность
  ВЫВОДИТСЯ из `m_template`.
- **⚠ `:A ::- T;` (тип-цель) — ВТОРОЕ имя существующего типа (не новый):** тот же `TypeId`; LHS вводится как
  НОВОЕ имя и обязан быть свободен. `=` — ТОЛЬКО для реализации/доопределения объявленного типа по RHS
  record/native. Экспортируемый синоним — `checkExportedTypeVisibility` (private — ошибка).
- **⚠ Цепочки namespace-алиасов:** целью `a :- b::;` служит уже привязанный namespace-алиас этого модуля;
  `NamespaceAliasRecord` хранит КОНЕЧНУЮ цель (один хоп), цикл недостижим (однопроходность: цель
  объявлена до алиаса).
- **⚠ `-Wbuiltin-override` (дефолт warning):** повторное `=`-определение уже реализованного builtin-типа
  (напр. GMP + OpenSSL длинных чисел) — переопределение встроенного ТИПА (НЕ модуля). Первая реализация
  сохраняется, повторная игнорируется; `-Wbuiltin-override=ignore` гасит диагностику.
- **⚠ `=`-тело builtin: строгое ПОКРЫТИЕ по ФОРМЕ метода:** ключ покрытия — `(bare-имя, константность)`
  (`std::map`, детерминированный порядок диагностик R42): `name()` и `name() const` — разные формы и
  покрываются раздельно (`seenSignatures`), дубль формы — ошибка. Каждая форма интерфейса обязана иметь член
  `=`-тела (`%name`/`name`) — иначе error «interface method … has no implementation»; лишние члены (не из
  интерфейса) допустимы (объявляют доп. C++-члены, интерфейс Trust не расширяют). `@[override]` без цели — ошибка.
- **Методы:** `findMethod` односторонний (обычное имя находит и обычный, и нативный метод); инвариант «одна форма
  имени».
- **Деструктуризация `t1..tN := [...]`** — точная привязка по арности; вложенная не поддерживается;
  rest-цель == источник — `pop_front`; аннотация на rest-цели — Error.
- **Нативные шаблоны-типы** регистрируются абстрактным шаблоном (НЕ как функция); резолв `vector<Int32>`
  интернирует инстанциацию; дубль C++-имени со встроенным — Warning.

- **⚠ C++-зависимости namespace-области наследуются типом:** `class_decl_analyzer`/`type_decl_analyzer`
  дополняют `CppTypeFacts::preprocIncludes`/`libs` директивами `NamespaceScope::scopeIncludeDirectives()`/
  `scopeLinkLibs()` (on-use). `wrapperize`-класс по-прежнему публикует on-use заголовок модуля-владельца,
  а include/link базиса собирает кодоген на эмиссии. На `ScopeBlock` допустимы ТОЛЬКО `@[include]`/`@[link]`
  (`isScopeIntegrationAttribute`); прочие атрибуты и не-namespace (label) блок — ошибка
  (`checkScopeAttributes`; отдельного carrier'а в матрице объявлений нет — область проверяется здесь же).

- **⚠ Применимость C++-атрибутов — единая матрица `attr_applicability`:** анализаторы
  сообщают только вид носителя (`Variable`(модульная)/`LocalVariable`/`Field`/`StaticMember`/`Parameter`/
  `ReturnType`/`Function`/`Method`/`FunctionAlias`/`NativeImport`/`Type`/`TypeAlias`/`TypeSynonym`/
  `TypeUsage`/`NativeMember`/`EnumMember`/`LiteralElement`/`LambdaCapture`/`DestructureNonDeclarationTarget`/
  `IfStatement`/`Statement`); таблица «атрибут × носитель», аргументы (`reason`/`visibility`/`aligned`/
  `section`) и взаимоисключения (`likely`×`unlikely`, `always_inline`×`noinline`, `packed`×`aligned`,
  `hot`×`cold`) — только там. Матрица покрывает и языковые C++-квалификаторы (`readonly`/`thread_local`/
  `comptime`/`virtual`/`override`), поэтому второй таблицы применимости в анализаторах быть не должно (R1).
  `TypeSynonym` (`::-` с ТИП-целью / именованный набор), `FunctionAlias`, `NativeImport` и `NativeMember` не имеют
  C++-декларации → новые атрибуты отвергаются; `::-`-импорт НАТИВНОГО класса использует носитель `Type`
  (C++-декларация существует). Исключение — `readonly` на `NativeMember` (`^` — const
  метода/поля интерфейса), на `TypeUsage` (`x : @[readonly] Int32`) и на `Method` (C++ `const`-метод;
  ctor/dtor запрещены). Синтетический элемент литерала (invalid range) с `ReadOnly` — внутренний маркер
  `$^`-capture: applicability его пропускает; пользовательский атрибут на элементе литерала отвергается.
  Атрибут на типе-использовании — `TypeUsage` (кроме readonly — отказ). `aligned` ограничен 2^28;
  локальная переменная принимает только `deprecated`/`maybe_unused`/`aligned`.

- **⚠ `-Wreserved-identifier` (дефолт warning):** проверяется КОДИРУЕМЫЙ C++-идентификатор
  (`utils::encodeIdent`), а НЕ сырое trust-имя — иначе смешанные имена (`_Foo中`→`u_…`) дают ложное
  срабатывание. Единый предикат `utils::isCppReservedIdent` (`__` где угодно | `_`+ПРОПИСНАЯ).
  Покрытие по анализаторам: var/поле — `var_decl_analyzer`, параметр — `func_decl_analyzer`,
  функция/метод — `validateReservedFuncName` (`func_signature_check`), тип — `type_decl_analyzer`,
  элемент enum — `enum_decl_analyzer`. Отдельной проверки в `class_decl_analyzer` НЕТ (поля/методы
  покрыты перечисленными анализаторами).
- **⚠ Член сумы-типа (`:Enum`/`:Variant`) — общий резолв и финализация:** `resolveSumMemberAnnotationType`
  (аннотация члена → канонический TypeId + «unknown member type») и `finalizeSumTypeName` (alias-ключи +
  биндинг имени + `count()`) — ЕДИНЫЕ точки в `type_declaration`; домены Enum/Variant остаются раздельными
  (различающаяся семантика — свои зоны).


- **⚠ Нативный класс `%cpp`: решение «обёртка/алиас» — здесь (владелец `class_decl_analyzer`).**
  `wrapperize = !importAlias && C++-имя RHS != ПОЛНОЕ trust-имя && !array-unified`. `importAlias` —
  оператор объявления: `::-` (ALIAS_TYPE, `analyzeTypeDefine`) → `true` (проекция C++-класса, обёртки НЕТ);
  `::=` (TYPE_CREATE, `analyzeTypeDecl`) → `false` (новый номинальный класс; обёртка при несовпадении имён).
  Сравнение — с `TypeResolution::qualifiedTypeName` (в области имён `ncd.text()` короткое). Кодоген predicate
  НЕ пересчитывает — читает C++-имя типа (`declCppFacts`→`declaredCppName`): обёртка (сгенерированный
  класс-наследник) либо чистый алиас.

- **⚠ Статические члены record/class (`@::name`):** record-анализатор НЕ кладёт их в `fields` формы (иначе ICE `emitCppClass`), а регистрирует как статический член (`methods().addMethod(rec_id, key{isStatic}, fn)`), материализует `VarDecl::inferredType` (тип — из символа, как у полей) и `m_nativeOwner=rec_id` (owner-projection). Кодоген: `static <type> <name>;` в `.hppt`, `<Owner>::<member> = init;` в `.cppt` (для класса-шаблона — определение-шаблон: `template<...>` + владелец с `<T>`). Ссылочные статические данные отвергает семантика (lifetime escape), КРОМЕ указателя на строковый литерал (pointee статической длительности). Нативный статик-член с ref-квалификатором: тип берётся из `IdentType::resolvedState` + `applyRefAttrs` (иначе `@[reftype]`/`^` терялись и эмитился pointee).

## Relations

- `semantic/core` (обход/резолв), `types` (реестр/identity/полнота), `semantic/typer` (типы полей),
  `semantic/verify` (проверки).
