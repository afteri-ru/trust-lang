# MEMORY.md

> scope: include/semantic/core
> role: persistent-memory
> last_reviewed: 2026-12-24
> review_period: 30

## Architecture

Ядро обхода: `NameResolutionPass` владеет обходом и скоуп-стеком и издаёт события; анализаторы подключаются
через `InlineAnalysisHook`, `SemanticPassRunner` — упорядоченный реестр хуков. `AnalysisContext` — агрегат
без логики: `SymbolTable` + `NamespaceScope`, `TypeResolution` (резолв типов/модульных ссылок), `ExprFacts`
(type-state), `AnalysisState` (LSP-проекция, module-набор, recovery-факты, ожидаемые типы выражений). `captureLastResult` — пре-семантический проход.
Детали зон — в `MEMORY.md` подкаталогов `decl/`, `typer/`, `ref/`, `verify/`.

## Facts and invariants

- **⚠ `IdentName::resolvedTypeId` — ЕДИНЫЙ вход `materializeResolvedTypeId` (D4/[fact.single-derivation]):**
  запись факта ровно один раз; повтор с той же identity идемпотентен, с иной/невалидной — ICE.
  Прямые присваивания `resolvedTypeId =` в потребителях запрещены (см. `type_materialization.hpp`).

- **`resolveTypeRef` различает псевдо-имя `$`:** `type_name` с текстом `$` (форма `:$`) резолвится
  в `NamespaceScope::currentTypeBodyId()`; вне тела типа — ошибка (у `$` в позиции типа нет иного смысла).
- **⚠ C++-зависимости области — `NamespaceScope::scopeIncludeDirectives()`/`scopeLinkLibs()`:** единственный
  аксессор факта `@[include@]`/`@[link@]` с объемлющих `ScopeBlock` (внутренняя→внешняя, только
  namespace-области `sb.isNamespaceScope()`). Потребитель не хранит копию: анализатор типа материализует
  директивы в `CppTypeFacts` (on-use). `NameResolutionPass::doScopeBlock` валидирует носитель
  (`semantic::checkScopeAttributes`, см. `semantic/decl`).
- **⚠ `:$0` — значение, не тип:** Kind `ContextTypeValue` (текст `$0`) типизируется как нативный
  `:TypeInfo` и только при доступном приёмнике (символ `$0` в класс-скоупе метода); вне метода —
  ошибка. `$0` сначала синтаксический `ArgRefExpr` (role-unresolved); семантика по контексту понижает
  его до `SelfExpr` (приёмник `(*this)`) или диагностирует недоступность; отличать по Kind, не по тексту.
- **⚠ Встроенные вызываемые операции и квалифицированный член — идентичность из name resolution ([call.single-entity-and-axes]):**
  поиск имени материализует `IdentName::resolvedBuiltin` (intrinsic/runtime-символ по единому дескриптору
  `analysis/builtin_catalog.hpp::builtinCallableByName`) и `IdentName::resolvedStaticOwner` (тип-владелец
  `Type::member` — статическая или явная instance-форма; резолв типовой части — `lookupTypeName` +
  `MethodTable`). Потребители (`call_typer`, `verify`, `function_attrs`, `typer_base`) читают категорию/сигнатуру
  операции по `DeclId`/дескриптору, а не по тексту callee; имя владельца квалифицированного члена
  и builtin-идентичность потребителями не переразрешаются.
- **⚠ Неявный приёмник `$0` — ЕДИНЫЙ предикат `NamespaceScope::hasImplicitReceiver()`:** тело экземплярного (не `@::`) метода типа, не лямбда. Им пользуются `$0`/`self`/`this`/`: $0` и неявный доступ к членам: своё поле идёт штатным символом класс-скоупа (Storage::Field — сохраняет вывод типа поля/потоковые проверки), унаследованное/dot-поле переписывается в `MemberAccess(SelfExpr, ident)` (штатный AccessResolver), вызов метода (`m(args)`/`.m()`) — `typeImplicitMemberCallIfAny` (у `m_left`-формы SelfExpr подставляется в `doAccess`); вне приёмника (static-метод/лямбда/вне типа) член — `SemanticInstanceMemberWithoutReceiver`, `$0` — `Semantic0Current`.
- **⚠ `resolveTypeRef` разрешает и МАТЕРИАЛИЗУЕТ факт в узле аннотации:** identity пишется в
  `IdentName::resolvedTypeId`, полный тип с квалификаторами — в `IdentType::resolvedState` (ОДИН раз, кэш).
  Анализаторы не переприменяют attrs аннотации — только attrs узла объявления (`applyRefAttrs`). Кодоген
  читает тип из узла и не резолвит имя. Тип-имена в позициях `Ident` материализует `recordTypeName`.
- **⚠ Тип-аннотация `Elem[N]` применяет размерности и к ПОЛЬЗОВАТЕЛЬСКОМУ типу (record/class):**
  резолв имени пользовательского типа в `TypeResolution` идёт РАННИМ `return` из symbol-ветки (до
  общего пути размерностей builtin-элемента). Размерности `[N]` обрабатываются ПРЯМО в этой ветке
  (`getOrCreateArrayType`) — иначе `Row[2]` молча давал бы `Row` (дальше индексация → «type has no
  operator []»). Это основа compile-time коллекций (`@[comptime@] rows^: Row[N]`).

- **`captureLastResult` — ПРЕ-семантический проход** (`$^` переписывается до ядра). Источник
  значения: оператор-выражение (временная с инициализатором), декларация `x := ...` (само `x`),
  составной оператор — хвост КАЖДОЙ ветви в синтетическую `__trust_last_N := _` (`DeferredInit`,
  тип выводится из присваиваний); `try` без явных `catch` — синтезируется ветвь перехвата (пишет во
  временную `:Any` перехваченный исход по классу блока), иначе путь исхода молча терял бы
  значение. Проход спускается в тела вложенных `FuncDecl` (лямбд) и считает маркер `CheckAreaStmt`
  (DSL-макрос `return`) прозрачным (иначе пара источник→потребитель разрывается). Привязка
  проверяется ПРОБОЙ до мутации AST, иначе неудача оставила бы присваивания необъявленной временной.
- **`rewriteChainedComparison` — ПРЕ-семантический проход** (после `captureLastResult`): `a<b<c`
  переписывается в `a<b && b<c`, средний операнд — синтетическая `__trust_cmp_N` (вычисляется один
  раз, left-to-right, short-circuit). Вложенные цепочки переписываются в операндах ДО создания
  временной. Скоуп временной — тот же, что у выражения: список операторов; для init-условия
  `if`/`while`/`match` — в `m_init` (видит init-объявления); для биндингов `with` — в `m_locks`
  (иначе ссылка среднего операнда на init-переменную/биндинг ломает видимость). Цепочка в условии
  `while`/`do-while` запрещена (переоценка на каждой итерации → `ErrorExpr` + диагностика).
- **⚠ WRITER-доступ к реестру `types` — capability зоны записи ([types.owner-of-form]/[layer.owner-transfer]):** `AnalysisContext(ctx, TypeSystem&)`
  и `TypeResolution(ctx, TypeSystem&)` получают `TypeSystem&` (владелец — `Pipeline`) и отдают его через
  `registry()`; фасад `Context` mutable-реестр не предоставляет (`types()` — только `const`). Новые писатели
  берут реестр через `registry()`, а не через `ctx.types()`.
- **⚠ `@_CHECK_AREA_` удаляется В семантике:** узел обрабатывается по единому скоуп-стеку создателей
  областей и заменяется пустым узлом (иначе FAULT в транспиляторе).
- **⚠ whole-if/whole-match:** `IfStmt`/`MatchingStmt` открывают скоуп ХВОСТОМ (`doBranch`), НЕ в
  `doScopeContainer` — та возвращается до `typeExpr` и теряет scrutinee-пост-обработку match. Отдельные
  elseif/else/case НЕ заявляются.
- **⚠ Init-условия:** `doBranch` анализирует `m_init` ДО условия; else-if — вложенный `IfStmt`,
  открывающий собственный скоуп, поэтому видимость и shadowing (`-Wshadow`) — как в C++. `doLoop`
  использует `analyzeChildren` в порядке слотов: `m_init` идёт первым (`OWN_ROWS_FIRST`). `$^` в
  init/условии запрещён (диагностика требует сохранить значение в отдельную переменную).
- **⚠ Оператор `... = X` (using) — регистрация областей ПОИСКА, а не импорт:** пути накапливаются до конца
  области (`... = _` — ошибка); голое `n` пробует `prefix::n`, текст ссылки НОРМАЛИЗУЕТСЯ на `prefix::n`
  (иначе кодоген эмитит плоский C++-символ). Область проверяется на ВЫХОДЕ из скоупа (порядок not важен).
  Область — ТОЛЬКО namespace (тип владеет членским скоупом и отклоняется); только TRUST-имена.
- **⚠ Файлы/импорт и маски:** сайт импорта SCOPE-TRANSPARENT; файл не namespace-сегмент. Объявления
  импортированного файла регистрируются ПОЛНОСТЬЮ, исключённое маской имя — file-local ключ. Импорт НЕ
  транзитивен; повтор под тем же ключом — дубль.
- **⚠ Имя из импортированного модуля — через область имён/короткое имя:** импорт регистрирует
  объявления владельца в экспорт-поверхности; тип берётся из РАЗРЕШЁННОГО символа (не из текста),
  иначе аннотация без типа → ICE в HIR. Ссылочная форма `\path::name` не существует: модуль не является префиксом имени.
- **⚠ Имя-алиас (`f :- ...;`) — объявление ФАЙЛА, не безусловный экспорт:** file-private и локальный/блочный
  алиас в экспорт-поверхность НЕ входят. Модульный алиас (`\m :- \lib;`) — spelling→ModuleIndex, новой
  идентичности нет.
- **⚠ Неоднозначное голое имя** диагностируется на сайте ИСПОЛЬЗОВАНИЯ (`reportAmbiguousName`); `resolve` НЕ
  возвращает неоднозначную плоскую привязку. Материализация `resolvedTypeId` у ОБЪЯВЛЕНИЯ — через
  `lookupTypeName`.
- **⚠ duplicate-import:** ключ `(файл, depth, импорт, нормализованные маски)`; ОДНО сообщение на сайт импорта;
  разные маски/scope допустимы; ключи чистятся при exit scope.
- **⚠ Namespace/private:** при выходе из `::`/`name::` объявления переносятся в корневой файловый скоуп под
  `namespacePath()`. `__::` — file-private (ключ `(moduleIndex,name)`, виден всему файлу); `resolve` пробует
  private текущего файла, затем exported — private не протекает в импортёр. `_::` (protected) — плоская
  привязка ТОЛЬКО при доступе группы (`canAccessProtected`, правило `types/names.hpp`; доступ вычисляется ОДИН
  раз на часть сайта и передаётся и в `pushImportScope`, и в `bindImportedModule`). `namespacePath()` кэшируется
  по `(depth, creator скоупа)`.
- **⚠ Инварианты хуков/опций:** `declareOrComplete` НЕ перемещает `Symbol` (копирует) — `onDeclare` видит
  полноценный Symbol; `-q` подавляет только Warning/Note; feature-флаг и DiagId не делят cli-имя.
- **⚠ Класс-скоуп открывается/закрывается ТОЛЬКО через `NameResolutionPass::enterScope/exitScope`** (фреймы
  синхронны со скоуп-стеком). Прямой `symbols().push/pop` ЗАПРЕЩЁН (рассинхронизирует хуки).
- **⚠ Лямбда — особый путь в `analyzeNode`, НЕ `analyzeFuncDecl`:** имя НЕ регистрируется в объёмлющем скоупе;
  захваты резолвятся ДО открытия скоупа лямбды; локальные имена нормализованы в `$name`. Захват по
  значению `[name]` (копия) и по ссылке `[&name]` (алиас value-источника; вид — `Capture::m_refCapture`);
  захватывать можно ТОЛЬКО automatic-локальные/параметры (глобальные/статические — диагностика:
  в теле они видны по имени); конфликты захват↔параметр/нормализованные дубликаты/захват
  функции/типа/`$0` — ошибки. После тела вызываются общие проверки `validateFuncDefaults` и
  `checkReturnTypeQualifiers`/`checkReturnRefMarkers` (паритет с функцией); типовые паки/наборы типов
  в сигнатуре лямбды — явная ошибка. **Generic-лямбда:** `<T>`-scope активируется
  (`pushFuncTemplateParamScope`) ДО анализа сигнатуры/тела и живёт до типизации значения; тип значения —
  номинальный closure-тип (`buildLambdaValueType`, `ClosureTypeData{signature, DeclId}`) и материализуется
  в `FuncDecl::inferredValueType`. Обычная лямбда — `FunctionTypeData`. Есть синтетическая
  метка-имя → `return v;` валидируется по `currentFunc()` и понижается в `return`.
- **Ловушка ContextMacroExpander:** обход детей — через `collectChildren` (ссылки на слоты для замены);
  мутирующий `onNode` возвращает true, если заменён.
- **⚠ trust-контракты:** `collectChildren()` их не отдают — ядро обрабатывает явно; severity `-Wsolver`
  действует только когда `--solver-mode` НЕ задан. Правила Pre/Post и защита от авто-вывода — в
  `verify/MEMORY.md` (авторитет).
- **⚠ `bareLocalName` (срезает `$`) ≠ `utils::bareName` (срезает `%`/`^`):** разные домены имён (локальные
  переменные vs ключ метода); не смешивать.
- **⚠ `1:Bool < 5` парсится как СРАВНЕНИЕ** (ловушка шаблон-аргументов, учитывается в резолве типов).
- **⚠ Встроенные рефлекторы (`name`/`_name_`): единственный путь — `doCall` → `expandReflectCall`**
  (`core/reflect_expander`; зоны `core/reflect/{value,diag,member}`). Модель — **хэндл сущности** (аналог
  C++26 `std::meta::info`): хэндл-выражения `type_of_`/`decl_of_(имя)`/`member_of_(:T,"член")` задают
  сущность (тип/объявление/член), запросы (`name_of_`/`type_of_`/`structure`/`annotations_*`/`access_of_`/
  `is_alternative_`/`value_of_`/`is_*`/`data_members_of_`/…) применяются к ней. Хэндл не существует в
  рантайме — он обязан быть аргументом запроса. Типовая идентичность — `:MetaInfo` (носитель
  `trust::MetaInfo`; AST-узел `TypeInfoExpr` kind `TypeInfoRef`, кодоген `visit_TypeInfoRef`); атрибуты поля
  record — у AST-объявления члена по `DeclId` (`findFieldAccess`+`declNodes`); атрибуты объявления —
  `_decl_of_` → `attributeOwnerOf`. Второго поиска поля/объявления нет ([fact.owner]/[fact.single-derivation]/[fact.no-ordinal-coupling]).
  **⚠ Род члена различается по фактам владельца (`Entity::Member`):** константа-enum, альтернатива
  варианта и константа-член варианта — это ТРИ разных рода (`kEnumEnumerator`/`kVariantAlternative`/
  `kVariantConstant`); `is_alternative`/`value_of` контрактно проверяет род (неверный — ошибка, а не
  тихий ответ). `parent_of` даёт тип-владелец члена (`Entity::owner`) как `:MetaInfo`.
  Сигнатура функции (`return_type_of`/`parameters_of`) читается из `FunctionTypeData` типа объявления.
  **⚠ `value_of` по перечислителю enum:** результат — `:Int64` литерал, но `reflect_expander` помечает
  узел `Literal::enumValueOrigin` (`TypeId` enum + имя члена) — кодоген печатает его символьно
  (`<Enum>::<MEMBER>.value`); у константы-члена варианта пометки нет (число).

- **⚠ Класс-скоуп включает RECORD-тип:** `namespacePath()` берёт имя и у creator `ClassDecl` (нативный класс), и у `StructDecl` (пользовательский record) — record это та же класс-скоуп. Поэтому `@::`/`@_NAMESPACE_` в теле record раскрываются в `ns::Type`, а `@::field` → `ns::Type::field` (статический член); иначе маркер статики терялся бы до анализатора.
- **⚠ Статический член `@::N` доступен БЕЗ квалификации в теле типа (метод/поле):** `resolveSimple` при отсутствии прямого попадания голого имени пробует `namespacePath()::<name>` (класс-скоуп; символ зарегистрирован как `Type::N`). Текст ссылки НОРМАЛИЗУЕТСЯ на квалифицированное имя — кодоген эмитит `C::N` (forward-объявление не требуется).
- **⚠ Квалифицированный `Type::member` в выражении (напр. `std::string::npos`):** при отсутствии готового
  символа в `lookupOrError` имя делится по последнему `::`, тип-получатель резолвится `lookupTypeName`,
  член ищется `findStaticMethodInfo` (включая abstract/builtin-overlay инстансов шаблонов). Результат
  материализуется как `valueType`/`exprType` и `IdentName::resolvedStaticOwner` — кодоген печатает
  `<C++-тип получателя>::<member>`; плоская регистрация std::string::member для алиасов (`std::string` и т.п.)
  не сработала бы.
- **⚠ Injected-class-name (C++): в теле типа имя САМОГО типа доступно как тип** — `lookupTypeName`/`injectedClassNameType` при `insideTypeBody()` и совпадении имени с последним сегментом `namespacePath()` возвращает `currentTypeBodyId()` РАНЬШЕ symbol-резолва; `resolveSimple` не возвращает конструктор-`FuncDecl` с тем же именем как значение. Иначе конструктор (`C(...)`) с тем же именем затеняет символ типа в класс-скоупе → `type 'C' not found` в методах, объявленных ПОСЛЕ конструктора (I-006), и `c := C(3)` в теле C типизируется как `Any`.

- **⚠ Recovery невалидной сигнатуры (N4):** `AnalysisState::invalidSignatures` (факт прогона) + `Symbol::declaredInvalid`;
  `func_decl_analyzer` помечает объявление при фатальной ошибке сигнатуры, `analyzeFuncDeclNode` не анализирует
  тело, `call_typer` не даёт каскада на вызове. `-q` подавляет и Warning, поэтому diag-тесты warning-ов идут без `-q`.
- **⚠ Унаследованное поле по короткому имени (`lookupOrError`):** если `findFieldAccess(currentTypeBodyId())`
  находит поле базы — адресная ошибка с fix-it `self.<field>` и note, без positional-подсказки.

## Relations

- `semantic/decl`, `semantic/typer`, `semantic/ref`, `semantic/verify` (зоны-потребители), `symbols`
  (`SymbolTable`), `types` (`TypeResolution`), `module_loader` (экспорт-набор/видимость), `ast` (узлы/слоты).
