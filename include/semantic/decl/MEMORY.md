# MEMORY.md

> scope: include/semantic/decl
> role: persistent-memory
> last_reviewed: 2026-12-29
> review_period: 30

## Architecture

Анализаторы объявлений: `DeclAnalyzer` — фасад над анализаторами переменной/функции/деструктуризации;
type-объявления разделены по зонам ответственности: `type_decl_analyzer` (новый тип/алиас/native-реализация),
`enum_decl_analyzer`, `variant_decl_analyzer`, `record_decl_analyzer`, `class_decl_analyzer`. Общие правила
объявления (ввод имени типа, экспорт-проверка любого вида, регистрация метода/базы) — `type_declaration`.
Проверки сигнатуры — `func_signature_check` (`validate*` — fatal, `check*` — report-only); порядок вызовов —
`analyzeFuncDecl`. Дополнительно: `exported_signature_check`, `type_completeness`.

## Facts and invariants
- **⚠ `@[final@]` — семантические факты на `types`, а не чтение AST:** метод — `CallableOverload::isFinal` (рядом с `isVirtual`; перегрузка владеет фактом, в т.ч. оператор-методы), тип — `TypeDescriptor::isFinal` + аксессор `TypeStore::isFinalType` (доступно и для импортированных баз, где узел-атрибут недоступен по `TypeId`). Предикат «метод виртуален» (`@[virtual@]`/`@[override@]`/`@[final@]`) — ЕДИНЫЙ `methodDeclaresVirtual` (`attr_applicability`); используется регистрацией, проверкой полиморфизма и `function_attrs`. Проверки в `record_decl_analyzer::validatePolymorphismAttrs`: `final`-метод обязан быть виртуальным; переопределение `final`-метода базы (поиск по прямым базам — `findMethodInfo` сам обходит базы и отдаёт владельца) и наследование от `final`-типа — ошибки. Кодоген печатает `final` (метод — завершающий in-class, класс — после имени).
- **⚠ Матрица атрибутов = таблица `attrs` (`builtinAttrRule`).** `attr_applicability.cpp` — только
  тексты/проверка аргументов; `AttrCarrier` — `trust::AttrCarrier` (алиас в semantic). `include`/`link`/`cpp_std`
  помечены `m_scopeLevel`; functional-атрибуты — `m_functional` (оба флага — из таблицы).
- **⚠ Разметка `@[dependent@]`/`@[releases@]` методов типов:** методы `:Class`/record/`::-` НЕ обходит
  `FuncDeclAnalyzer` (ClassDecl/StructDecl — `doSkip` в name resolution); их метки по `DeclId` ставят
  `record_decl_analyzer`/`class_decl_analyzer`, у `=`-реализаций builtin — `type_decl_analyzer`. Ключ —
  `DeclId` (`f.declId()`), в `MethodTable::addBuiltinMethod` он же кладётся в `CallableOverload::decl`.
  Применимость проверяет единая `applyMethodAnalyticAttrs` (`type_declaration`): `@[container@]` — только
  на шаблоне (диагностика на типе/методе/поле/функции); `@[releases@]` — метод любого типа (класс или
  контейнер), безусловно сбрасывающий зависимое состояние получателя. Метки ставятся ПОСЛЕ успешной
  регистрации сигнатуры. Оператор-метод получает реальный `DeclId` (`f.declId()`, [call.single-entity-and-axes]); `@[dependent@]`/`@[releases@]` на
  операторе диагностируются по `f.m_isOperator` (`SemanticAttributeIsNotSupported`), а не принимаются молча.

- **⚠ Базовые инициализаторы конструктора:** ведущие операторы `:Base(args);` в теле конструктора до его анализа — это `FuncDecl::m_baseInits` (DictLiteralNode prefix, `resultState` = базовый TypeId); валидируются как прямые базы и эмитятся в C++ mem-initializer-list (`sig.trail += " : Base(args)"`), не как выражения тела.
- **⚠ Adoption (`Name ::- TTemplate<:Arg> { }`) — привязка к инстансу trust-шаблона без смены TypeId:**
  `analyzeTypeDefine` распознаёт `ClassDecl::isTemplateAdoption()`. Если `Name` ПРЕДОБЪЯВЛЕН (builtin или
  пользовательский) — сохраняет свой TypeId и получает интерфейс инстанса + C++-проекцию аргумента
  (`BigInteger ::- TBigInteger<:BigIntegerGmp> { };`); иначе `Name` — НОВОЕ имя типа-инстанса (тот же TypeId).
  Инстанс: `getOrCreateRecordTemplateInstance(tmpl, SELF)` (SELF=`Name` либо тип-аргумент). Члены переносятся
  в overlay МАТЕРИАЛИЗУЮЩЕ (`MethodTable::memberKeysOf`/`findMethodInfo` — raw `methodsOf` их не материализует);
  C++-имя члена = trust-имени (методы шаблона — форварды `:= ...`); C++-факты (include/libs/имя) — из
  типа-носителя (аргумента). Кодоген adoption-узел НЕ эмитит. Грамматика: `template_param: type_class` — тип-аргумент `:T`.
- **⚠ Ввод имени типа — ОДИН путь (`type_declaration`):** `bindTypeName` (новый тип: `declare` →
  `Duplicate`/`AlreadyRegistered`, hooks только на `Inserted`) и `completeForwardTypeName` (record:
  тот же TypeId завершает forward, чужое объявление того же spelling — не дубль, другой TypeId — ошибка;
  hooks при завершении НЕ уведомляются). Конструкторы типов дают только своё payload; второго пути
  регистрации имени/хуков нет ([fact.owner]/[fact.single-derivation]).
- **⚠ Метод/оператор и база — единые точки:** `registerMethodSignature` (дубль по параметрам → диагностика, иначе
  `addMethod`, вид — параметром `what`) + `registerMemberOperator` (валидация формы `validateOperatorDecl` +
  запись оператора под системным именем; operator не адресуем значением — символ в таблицу символов не попадает) и
  `resolveBaseTypeRef` (снятие `:` + резолв + `unknown base type`);
  record и native class используют только эти точки (правила не дублируются). `validateClassBases` возвращает
  разрешённые базы (record / нативная / исключительная) — их регистрирует `setBaseClasses` (нативный `::-`/`::=`
  и `=`-реализация builtin; C++-иерархия исключений объявляется в `.src`).
- **⚠ Тела-less свободный оператор над НАТИВНЫМ типом → нативный импорт:** `analyzeFuncDecl` (после
  `validateFreeOperatorOperand`) помечает его `m_bindsNativeCpp` (критерий — `freeOperatorHasNativeOperand`:
  нативный класс/шаблон среди параметров). Кодоген тогда НЕ эмитит ни реализацию, ни делегатор; нативность вызова он читает
  из объявления выбранной идентичности (`CallSelection::callee`), вызов — ИНФИКС (C++-символ задаёт C++). Операторы объявляются на
  ВЕРХНЕМ уровне модуля типа (namespace-блок дал бы `ns::_eq_` — не находится потребителем).
- **⚠ Типовые параметры native-шаблона — РАЗЛИЧИМЫЕ named (по индексу):** `class_decl_analyzer`
  регистрирует каждый параметр `getOrCreateTemplateParamType(name, owner=cls, index)` (несколько параметров
  не сливаются в один абстрактный `TemplateParam`). Встроенные контейнеры используют sentinel `TemplateParam`.
  Без различения `instantiateNativeTemplateMethod` не смог бы подставить второй аргумент.
  Module isolation (`validateFreeOperatorOperand`) для инстанса native-шаблона читает модуль АБСТРАКТНОГО
  шаблона (`nativeTemplateOwner`) — инстанс модуля не несёт.

- **⚠ Атрибут объявления типа с именем-с-':' ставится ПОСЛЕ двоеточия** (`: @[coroutine@] Point ::= ...`,
  `: @[awaitable@] Alias ::- T;`): продукция `type_class: COLON attr name_no_attr` привязывает атрибут к
  имя-терму слева (канонический носитель). ПРЕФИКСНАЯ форма `@[coroutine@] :Point ...` — синтаксическая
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
  потока: слоты `@[virtual@] run`/`on_error` вызываются нативной базой по стабильному C++-имени).
  **Базы record/class хранятся отдельным полем дескриптора, НЕ `baseType`** (см.
  `types/registry/MEMORY.md`): иначе `getDesugaredTypeId()` схлопнул бы производный в базовый. Struct не наследует — ошибка. Forward `:= ...` для поля — ошибка; Struct default
  ЗАПРЕЩЁН (NSDMI), только `:= _`. **⚠ POD-предикат поля — ЧАСТИЧНЫЙ (`decl/pod_predicate.hpp`, [fact.delegated]/[write-point-check]):**
  семантика отвергает только ЗАВЕДОМО не-POD поля (класс-инстанс, ссылки-обёртки/ссылки, строки, `Any`,
  изменяемый массив); неизвестные/нативные типы остаются вердикту C++ `static_assert` ([fact.delegated] — layout не
  моделируется). Шаблон-классы: класс-скоуп до резолва баз; конструктор `Box(...)` — по
  типу-цели. `@[virtual@]`/`@[override@]` — реализованы: `virtual`-метод (тело опционально; без тела →
  C++ `= 0`), `override` проверяется против виртуального метода базы (`CallableOverload::isVirtual`).
  `@[virtual@]` допустим и на члене `::-`-импорта нативного класса (носитель `NativeMember`): это ОПИСАНИЕ
  существующего C++-контракта (объявление не эмитится), по нему проверяется `@[override@]` trust-наследника.
  Конструктор — член с именем КЛАССА, деструктор — `~Имя` (маркер `~` восстанавливается в `FuncDecl`;
  оба эмитятся как C++ ctor/dtor без типа возврата/суффикса). **Виртуальный деструктор** `@[virtual@] ~Имя`
  (грамматика — продукция `attr TILDE name call …`) эмитится C++ `virtual ~C` (идиом полиморфного удаления).
- **⚠ `member = value` в теле класса — ПРИСВАИВАНИЕ существующему члену, НЕ объявление** (концепция языка:
  `:=` объявляет, `=` присваивает). Конвертер кладёт такой член узлом `AssignOp`. Присваивание/override
  существующего (наследованное поле / static-член) НЕ реализовано, поэтому `record_decl_analyzer` и
  `class_decl_analyzer` выдают явную ошибку `SemanticMemberEquals` ([diag.fail-closed]: без диагностики член молча терялся).
  Объявление нового члена — только `:=`. Парсер `member_name EQ assign_expr` оставлен (разбор + `AssignOp`).
- **⚠ Нативный класс импортируется `::-` (`X ::- %std::...{...};`); `::=` создаёт НОВЫЙ номинальный**
  **класс и предупреждает `-Wnative-import-alias`.** Оба варианта — узел `ClassDecl`, обработка —
  единый путь `analyzeNativeClassDecl` (`analyzeClassDecl` + материализация имени `left`); узел-ребёнок в
  `analyzeNode` — no-op (иначе двойная регистрация). Методы/поля — через `addMethod`; **поле без типа или
  не-найденное — ERROR, НЕ `Any`.** Члены: статический — имя с `::`, экземплярный — без. Шаблонность
  ВЫВОДИТСЯ из `m_template`.
- **⚠ Член `::-`-ИМПОРТА С ТЕЛОМ = member-level export (`importAlias==true`):** мы даём реализацию члена
  ВНЕШНЕГО C++-класса; кодоген эмитит его OUT-OF-CLASS (`<Owner>::<member> { ... }`, `.cppt`).
  Двухчастная обработка (как у record): `analyzeNode(member)` — анализ сигнатуры/тела (`ClassDecl`
  пропускается семантическим проходом `doSkip`, без него тело не типизируется — DSL-маркеры `@…`/CheckAreaStmt
  дошли бы до кодогена → ICE), ЗАТЕМ штатный РУЧНОЙ путь ниже (`registerMethodSignature` → MethodTable;
  ручной путь НЕ пропускается — иначе член не вызываем). Member-ОПЕРАТОР с телом тоже проходит оба шага.
  У СОЗДАВАЕМОГО класса (`::=`, `importAlias==false`) тело члена — ОШИБКА (`SemanticNativeClassMember`,
  12263): C++-декларация не эмитится, тело потерялось бы. Текущий объект в теле — `$0` (объявляется в
  класс-скоупе `analyzeClassDecl`, как у record; кодоген эмитит `(*this)`).
- **⚠ Член-ТИП нативного алиаса (`:name ::- T;` в теле `::-`) — интерфейсный член-тип:** анализируется
  в класс-скоупе (короткое имя), регистрируется в `TypeDescriptor::memberTypes` (`MethodTable::addMemberType`)
  и как ГЛОБАЛЬНЫЙ символ `Owner::name` (внешняя адресация; short-имена класс-скоупа не переживают выход).
  Поддержан ТОЛЬКО алиас (`::-`); иной вложенный тип → `SemanticNativeMemberType` (не тихий пропуск).
  Обрабатывается ДО `requiredText(*member)` (у узла-`TypeDecl` нет текста — иначе `requiredText`-ICE).
  Внешняя адресация инстанса `Owner<...>::A::B::…` — typed-ссылка (`IdentType::m_memberPath`, грамматика
  `t_member_core`), резолв — `TypeResolution::resolveMemberTypeOf`/`memberTypeStep` (свёртка цепочки;
  подстановка native-шаблона на каждом шаге).
- **⚠ `Bool` на нативном алиасе РАЗРЕШЁН (исключение из «system name reserved»):** member-конверсия
  `Bool(): Bool` регистрируется как метод; кодоген транслирует в `static_cast<bool>(x)` (C++ `operator bool`).
- **⚠ Нативная привязка члена (`:= %cpp`) — ДЕЛЕГАТ (в т.ч. расширение):** `@[export@]` на члене — ошибка
  (`SemanticNativeExportIs`), а `%name` разрешён на ЛЮБОМ члене (`%seq_at` — проверяемая индексация;
  `%trust::fn` — расширение). Spelling сохраняется ЦЕЛИКОМ; форма (member/free) — кодоген по `::`.
- **⚠ Сигнатура ЧЛЕНА нативного класса материализуется отдельно:** член не проходит `declareFuncParams`
  (свободно-функциональный путь), поэтому `materializeMemberSignatureTypes` резолвит его аннотации
  (параметры + возврат) с активным scope типовых параметров МЕТОДА и даёт обычную `type '{}' not found`
  (иначе неразрешённый узел доходил до HIR-верификатора как ICE).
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
  (`std::map`, детерминированный порядок диагностик [determinism.reproducibility]): `name()` и `name() const` — разные формы и
  покрываются раздельно (`seenSignatures`), дубль формы — ошибка. Каждая форма интерфейса обязана иметь член
  `=`-тела (`%name`/`name`) — иначе error «interface method … has no implementation»; лишние члены (не из
  интерфейса) допустимы (объявляют доп. C++-члены, интерфейс Trust не расширяют). `@[override@]` без цели — ошибка.
  **⚠ Член `=`-тела builtin может быть ИМПОРТОМ интерфейса — forward `:= ...;` без реализации**
  (C++-реализация в классе-владельце, как у `::-`-члена): гейты «forward в `=`-теле — ошибка»
  (`SemanticMember`/`SemanticMemberIn`) сняты, все члены builtin импортируемы (в т.ч. ctor).
- **Методы:** `findMethod` односторонний (обычное имя находит и обычный, и нативный метод); инвариант «одна форма
  имени».
- **Деструктуризация `t1..tN := [...]`** — точная привязка по арности; вложенная не поддерживается;
  rest-цель == источник — `pop_front`; аннотация на rest-цели — Error.
- **Нативные шаблоны-типы** регистрируются абстрактным шаблоном (НЕ как функция); резолв `vector<Int32>`
  интернирует инстанциацию; дубль C++-имени со встроенным — Warning.

- **⚠ C++-зависимости namespace-области наследуются типом:** `class_decl_analyzer`/`type_decl_analyzer`
  дополняют `CppTypeFacts::preprocIncludes`/`libs` директивами `NamespaceScope::scopeIncludeDirectives()`/
  `scopeLinkLibs()` (on-use). `wrapperize`-класс публикует on-use заголовок модуля-владельца,
  а include/link базиса собирает кодоген на эмиссии. На `ScopeBlock` допустимы ТОЛЬКО `@[include@]`/`@[link@]`
  и `@[cpp_std@]` (`isScopeLevelAttribute`); прочие атрибуты и не-namespace (label) блок — ошибка
  (`checkScopeAttributes`; отдельного carrier'а в матрице объявлений нет — область проверяется здесь же).

- **⚠ Применимость C++-атрибутов — единая матрица `attr_applicability`:** анализаторы
  сообщают только вид носителя (`Variable`(модульная)/`LocalVariable`/`Field`/`StaticMember`/`Parameter`/
  `ReturnType`/`Function`/`Method`/`FunctionAlias`/`NativeImport`/`Type`/`TypeAlias`/`TypeSynonym`/
  `TypeUsage`/`NativeMember`/`EnumMember`/`LiteralElement`/`LambdaCapture`/`DestructureNonDeclarationTarget`/
  `IfStatement`/`Statement`); таблица «атрибут × носитель», аргументы (`reason`/`visibility`/`aligned`/
  `section`) и взаимоисключения (`likely`×`unlikely`, `always_inline`×`noinline`, `inline`×`noinline`,
  `packed`×`aligned`, `hot`×`cold`) — только там. Матрица покрывает и языковые C++-квалификаторы (`const`/`thread_local`/
  `comptime`/`virtual`/`override`), поэтому второй таблицы применимости в анализаторах быть не должно ([fact.owner]).
  **⚠ `checkAttrApplicability` — единая точка валидации АРГУМЕНТА `@[include@]`** (для всех носителей):
  незакрытый разделитель (`<vector`/`"foo`, `includeArgumentIsMalformed`) — `ErrorId::SemanticInclude`.
  `TypeSynonym` (`::-` с ТИП-целью / именованный набор), `FunctionAlias`, `NativeImport` и `NativeMember` не имеют
  C++-декларации → новые атрибуты отвергаются; `::-`-импорт НАТИВНОГО класса использует носитель `Type`
  (C++-декларация существует). Исключение — `const` на `NativeMember` (`^` — const
  метода/поля интерфейса), на `TypeUsage` (`x : @[const@] Int32`) и на `Method` (C++ `const`-метод;
  ctor/dtor запрещены). Синтетический элемент литерала (invalid range) с `Const` — внутренний маркер
  `$^`-capture: applicability его пропускает; пользовательский атрибут на элементе литерала отвергается.
  Атрибут на типе-использовании — `TypeUsage` (кроме const — отказ). `aligned` ограничен 2^28;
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

- **⚠ Статические члены record/class (`@::name`):** record-анализатор НЕ кладёт их в `fields` формы (иначе ICE `emitCppClass`), а регистрирует как статический член (`methods().addMethod(rec_id, key{isStatic}, fn)`), материализует `VarDecl::inferredType` (тип — из символа, как у полей) и `m_nativeOwner=rec_id` (owner-projection). Кодоген: `static <type> <name>;` в `.hppt`, `<Owner>::<member> = init;` в `.cppt` (для класса-шаблона — определение-шаблон: `template<...>` + владелец с `<T>`). Ссылочные статические данные отвергает семантика (lifetime escape), КРОМЕ указателя на строковый литерал (pointee статической длительности). Нативный статик-член с ref-квалификатором: тип берётся из `IdentType::resolvedState` + `applyRefAttrs` (иначе `@[reftype@]`/`^` терялись и эмитился pointee).

- **⚠ Вложенный тип в теле класса (`:Type ::= …;`):** ведущее `:` — маркер ВЛОЖЕННОГО типа (в имя не
  входит), отличает объявление типа от поля/метода; продукция грамматики `COLON name_no_attr
  trust_cond_seq CREATE_TYPE type_def_rhs` (RHS — общий `type_def_rhs`, унификация с объявлением верхнего
  уровня; bison без новых конфликтов). `record_decl_analyzer` анализирует член-`TypeDecl` в скоупе тела
  (короткое имя `Type` внутри) и объявляет ГЛОБАЛЬНЫЙ символ под КВАЛИФИЦИРОВАННЫМ именем
  (`qualifiedTypeName` = `namespacePath::Type` = `Class::Type`) — символы класс-скоупа не переживают выход
  из тела (как статический член, `declareGlobal`); `Symbol::decl` — узел-`TypeDecl` (иначе
  `typeNameOfSymbol` не классифицирует символ как тип и `Type.MEMBER` уходит в словарный путь `.at()`).
  **⚠ Кодоген поддержан для ВСЕХ видов объявления** (в т.ч. владелец-ШАБЛОН `<T> Box::Type`):
  `:Enum` (CPlain-`enum` и `Wrapped`-`trust::Enum`), `:Variant`, вложенный record/класс
  (`:Type ::= :Class{ … };`) и вложенный алиас
  (`::=` — `using …trust::Nominal…`; `::-` — второе имя, `using …`). Не поддержаны только вложенный
  record СО СВОИМ списком типовых параметров и внешняя адресация вложенного типа шаблон-владельца
  (`Box<Int32>::Kind`) — это фронтенд (парсер/резолв), не кодоген. См. `docs/content/ru/docs/types/class.md`.
- **⚠ `@[export("TAG")@]` на `:Enum` — конфигурируемые диагностики (default Error):** `EnumExportIntegral` (`-Wenum-export-integral=ignore`: тег на нецелом enum игнорируется, enum остаётся Wrapped), `EnumExportTag` (нет аргумента, `-Wenum-export-tag=ignore`), `EnumExportTagIs` (`::` в теге, `-Wenum-export-tag-is=ignore`), `EnumMemberAttr` (`used`/`section` на перечислителе CPlain, `-Wenum-member-attr=ignore`). Все — записи `SEMANTIC_DIAG_LIST` (`DiagId`, не `ErrorId`), выдаются через `ctx().report`; при ignore конструкция деградирует до валидной (Wrapped/тег по trust-имени/без variable-only атрибутов).

- **⚠ Виртуальные базы и повторное наследование (две РАЗНЫЕ диагностики):** база-тип может нести `@[virtual@]`
  (`RecordDecl`/`ClassDecl` → `TypeBase::isVirtual` → `BaseClass::isVirtual`); применимость атрибута на базе —
  матрица, носитель `BaseClass`. `record_decl_analyzer`:
  (1) `reportDuplicateDirectBases` — прямой повтор базы в списке (`:A, :A`) → `SemanticDuplicateDirectBase`
  (НЕЗАВИСИМО от `@[virtual@]` — в C++ `virtual A, virtual A` тоже недопустимо; при находке ромб-проверка
  не запускается);
  (2) `reportRepeatedBases` — ромб (предок достижим ≥2 путями через промежуточные классы по НЕ-виртуальным
  путям) → `SemanticRepeatedBaseClass`; виртуальная база учитывается один раз на весь обход. Чтобы под-объект
  был ОДИН, виртуальными должны быть ВСЕ рёбра в предка (C++: virtual — свойство базового спецификатора).

- **⚠ Forward-метод в классе завершается определением:** `registerMethodSignature` использует
  `MethodTable::findOwnMethodOverloadIndex/ownMethodOverload/completeMethodOverload` (единая запись перегрузки;
  forward-узел помечается `FuncDecl::m_forwardCompletedByDefinition` — кодоген его не эмитит). Повтор без
  forward — `SemanticWith`; forward с defaults требует их повторения на определении.
- **⚠ Default-конструируемость trust-класса — факт `TypeDescriptor::defaultConstructibility`:** вычисляется
  `record_decl_analyzer` (конструктор с 0 обязательных параметров / отсутствие конструкторов + default-базы;
  нативные и шаблонные — Unknown). Наследник прямой `NotConstructible`-базы диагностируется семантически
  (`SemanticBaseNoDefaultConstructor`) до C++; `Base.field = v` в конструкторе — Warning `-Wbase-field-init`.

- **⚠ Z18 `FuncDeclAnalyzer::checkTypeScopeExtension` ([call.single-resolver]):** свободная функция в области имени типа-получателя (`Type:: { ... }`) — член типа: контракт `@[supersede@]` (коллизия сигнатуры с членом без атрибута → `SemanticSupersedeAttributeRequired`; атрибут без члена → `SemanticSupersedeNoTarget`; атрибут вне type-scope → `SemanticSupersedeNotMember`; успешная замена → Warning `MemberSuperseded`); в `analyzeFuncDecl` после `registerFuncSymbol`; члены классов (`insideTypeBody`) и операторы не проверяются. Обычная свободная функция вне области имени типа — не член и через точку не вызывается.

## Relations

- `semantic/core` (обход/резолв), `types` (реестр/identity/полнота), `semantic/typer` (типы полей),
  `semantic/verify` (проверки).
