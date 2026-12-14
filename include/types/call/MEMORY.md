# MEMORY.md

> scope: include/types/call (+ src/types)
> role: persistent-memory
> last_reviewed: 2026-12-13
> review_period: 30

## Architecture

Единый конвейер выбора вызова и сигнатур: `overload_resolve.hpp` (`resolveCall`), `method_signatures.hpp`,
`binders.hpp`, `callable_info.hpp`, `template_unify.hpp`, `promotion.hpp`, `operator_registry.hpp`,
`int_literal.hpp`, `comparison_match.hpp` (совместимость операндов встроенного сравнения — языковое
отношение над типами); публичный доступ — `types/call.hpp`. ВЫБОР — `selectCallCandidate(const TypeReadModel&,
span<OverloadCandidate>)` (READ-ONLY, без `StructuralInterner`); `resolveCall(TypeWriteContext)` = селект +
инстанцирование `effectiveSig` template-aware кандидата. Селект без подстановки: шаблонная позиция
(унификация прошла) → `kExact`, конкретная → `overloadConversionRank`.

## Facts and invariants

- **⚠ Границы типового параметра (R59):** проверка члена-ВОЗМОЖНОСТИ (`_lt_`/`_eq_`/`hash`) идёт через
  ЕДИНЫЙ capability-предикат `bound_detail::candidateSupportsCapabilityMember` (`template_bound.hpp`):
  встроенные типы классифицируются по группе (`comparison_match.hpp::typeIsBuiltinHashable`,
  `typeSatisfiesIntrinsicOperator` — допустимое R58 сравнение), объявленные — по `MethodTable`
  (`candidateSatisfiesOperator`). Второго правила нет. `kHashCapabilityMember = "hash"` — имя
  члена-возможности хешируемости. В C++ constraint (`structuralRequirementExpression`) члены-возможности
  НЕ переносятся (их наличие строит целевой контракт `std::hash`/`operator<`) — проекция не сужает trust.
- **⚠ ГРУППА-КОНЪЮНКЦИЯ в границе (`<T op (X, Y, …)>`, R59):** ветка-набор несёт `conjuncts`
  (`TypeSetBranchData.conjuncts`) — кандидат обязан удовлетворить `root` И все `conjuncts` (ALL-pass,
  тем же `relation`), `boundViolationReason` проверяет их в одном проходе. Единого источника членов нет →
  `isUnionBoundParam`/`boundViewOf` трактуют ветку с конъюнктами как «нет доступа к членам» (как union).
  Одноэлементная группа нормализуется к обычной ветке (нет conjuncts). C++-проекция — AND внутри ветки с
  обязательным комментарием `/* trust-conjunction */`.

- **⚠ Один алгоритм выбора:** формы free/method/operator/`[]`/`()` отличаются только заполнением `arguments` и
  флагом `templateAware`.
- **⚠ Форма заполнения `arguments` зависит от наличия free-конкурента (C++ [over.match.oper]):**
  member-only операторы (`[]`/`()`, `allowFree=false`) разрешаются ПОЗИЦИОННО — неявный
  объект НЕ входит в `arguments` (нет free-кандидата, его ранжировать не с чем; форма как у
  `resolveCallablePositional`). Member+free (бинарные/унарные/deref) кладут получателя в
  `arguments[0]` (`objectOwner`), ранжируемый отдельным компонентом. **⚠ Ловушка:** у abstract-builtin
  (`:Array`/`:Str`/`:Tensor`) `MethodRef::owner` — АБСТРАКТНЫЙ тип, а не конкретный получатель
  (`StrChar`); ранжирование `arguments[0]` против `owner` дало бы `not viable`. Поэтому member-only
  операторы объекта не ранжируют вообще.
- **⚠ `OverloadCandidate::arguments` — записи `OverloadArgument{type,target,ranked}` (R14):** единственный
  контейнер аргументов кандидата; `target` — тип параметра СЛОТА (в т.ч. при непоследовательных слотах
  named-binding), `ranked=false` — подставленный default (в conversion ranking C++ не участвует).
  Все кандидаты одного вызова имеют одинаковое число РАНЖИРУЕМЫХ компонент.
- **⚠ Template-aware MEMBER-кандидат — неявный объект:** у generic-оператора member-формы `arguments[0]` —
  получатель; унификация идёт по `arguments[1..]`, объект ранжируется отдельным компонентом, а в
  `instantiateCallSignature` передаётся срез без объекта (иначе сдвиг pack-позиции).
- **⚠ Селекция READ-ONLY:** `selectCallCandidate` — только `TypeReadModel&`; `effectiveSig` строит только
  `resolveCall`.
- **⚠ `:Any` — КОНКРЕТНЫЙ тип:** `Any→Any` exact, `Any→concrete` not viable; `INVALID`-аргумент остаётся
  Any-like. Bound-путь — тот же кандидат, не второй алгоритм.
- **⚠ `Optional<T>`-параметр:** принимает значение, конвертируемое во внутренний `T`
  (`f(a? : Int32)` ← `5`); exact/Any-правила проверяются раньше, затем рекурсивно ранг `T`.
- **⚠ Унификация нативной ссылки с VALUE-аргументом:** для `<T> f(x: @[reftype("ref")@] T)` шаблонный
  параметр выводится из `pointee` ПАРАМЕТРА против аргумента (C++ снимает ссылку аргумента при связывании
  lvalue→T&), симметрично `overloadConversionRank`. **`dependent` — ИСКЛЮЧЕНИЕ:** это маркер ЗАВИСИМОЙ ссылки
  (сама ссылка может лежать ВНУТРИ объекта, передаваемого ПО ЗНАЧЕНИЮ), а не нативный ссылочный вид — снятие
  ссылки было бы неверным.
- **⚠ Native single-signature операторы/методы НЕ обходятся:** `[]`, `()`, унарные/бинарные всегда проходят
  `resolveCall`; C++-делегация — только native free C-linkage с единственной сигнатурой. Статические
  перегрузки native-класса — набор `SymbolOverload` с фиксированным C++-именем (без trust-суффикса).
- **⚠ Методы — структурный `MethodKey` → `MethodInfo`:** ключ хранит имя-форму (`name` +
  `isConst`/`isStatic`); запись — `overloads` + `isNative` (C++-проекция, НЕ идентичность).
  trust-spelling разбирается один раз `methodKeyFromSpelling`. `addMethod` ДОБАВЛЯЕТ сигнатуру
  (C++-идентичный дубль — `EXPECT`); другой ключ с тем же именем+константностью — EXPECT «одна форма
  имени». `findMethodInfo` отдаёт `MethodRef` с `owner`/`isNative`; перегрузку выбирает `resolveCall`.
  `hasOwnMemberName` запрещает дубль-поля.
- **⚠ Совместимость значений функционального типа — `function_type_match.hpp`:** `functionValueTypesCompatible`
  сравнивает `FunctionTypeData` (возврат/параметры/variadic/trust-бит; контракт цели требует контракт
  источника) и нормализует оба канонических написания void (`INVALID` и TypeId `:Void`);
  `callableSignatureOf` — единое извлечение сигнатуры значения/pointee адреса функции. Конверсия
  адреса функции в значение (`std::function`) — в `overloadConversionRank` и `unifyTemplateType`;
  вторая реализация запрещена.
- **⚠ Closure-тип (generic-лямбда) — номинальный:** `ClosureTypeData{signature, DeclId}`; в
  `functionValueTypesCompatible` closure НЕ конвертируется в `:Function` (generic-сигнатура),
  closure↔closure — только тот же TypeId; `callableSignatureOf` closure НЕ отдаёт; closure→`:Any`
  запрещён. Кодоген: именованный closure-класс `__trust_lambda_<DeclId>` (без `auto`), значение —
  конструктор этого класса.
- **⚠ `CallableParamInfo` (имена/default) НЕ входят в `TypeKey`/C++-суффикс:** сигнатура — только типы
  параметров; `CallableSignature::decl` (`DeclId`) — лишь КЛЮЧ целевого суффикса (владелец — `DeclCppFacts` в
  `target`), не сам факт. Методы инстанса record-шаблона НЕ копируются энергично — материализуются on-demand при первом
  доступе и мемоизируются в `desc->methods`. Пустые метаданные = native/builtin. AST-узлы в `types` НЕ
  хранятся.
- **⚠ `CallableParamInfo::defaultsDecl` — только `DeclId` владельца default-выражений:** узел AST не
  хранится (R1); адресация — `DeclNodeIndex` (`Context`). При завершении forward-объявления определением
  `decl_registry` переносит `defaultsDecl` forward-узла (владелец выражений), а не только `hasDefault`.
- **⚠ Единый конвертер целого литерала:** `0/1(+)`→Int8 (НЕ Bool), влезающий → минимальный знаковый Int,
  `>2^63` → BigInteger; Bool из `0/1` — ТОЛЬКО явная аннотация.
- **Продвижение арифметики — TypeId-aware, канонизирует алиасы:** `commonArithmeticType` всегда даёт знаковый
  Int32/Int64 для машинной арифметики (`isArithmeticGroup`); не-числовые операнды (символы/строки и пр.) →
  `INVALID_TYPE_ID`. Беззнаковый результат — только в `promoteSingleNumeric`.
- **⚠ Вывод инстанса нативного шаблона из конструктора — ЕДИНЫЙ вход `deduceNativeTemplateCtorInstance`**
  (`types/call/template_instance.hpp`, `Iter*(c)`/view-конструкторы): элемент источника — объявленный
  член-тип `value_type` (`iterableElementTypeOf`); второй путь вывода инстанса нативного шаблона ЗАПРЕЩЁН (R1/R2).
- **Доступ к членам/индексации:** операторный тип — record | native class | native template instance;
  отсутствие — явная диагностика; словарный/`Any`/`Bool` fallback ЗАПРЕЩЁН.
- **⚠ Глиф оператора — ОДИН источник:** строки-символы заданы в `utils/operator_spelling.hpp`
  (`trust::spell`); `OperatorInfo` хранит только `symbol` (+dunder/arity/флаги). C++-написание
  (`operator<symbol>`) — целевой кодек `TargetContract::cppOperatorName` (R37); число параметров
  (`operatorParamCount`) вычисляется здесь. AST-таблица `ast/binary_op.hpp` — проекция
  над теми же константами (round-trip — `operator_registry_test.EveryEntryIsSelfConsistentAndExpressible`). **⚠ `Arity::kIndex` — вариадический
  (1..N, C++23 multidim):** `operatorParamCount(kIndex)` = `nullopt`, минимальная арность — единый
  `operatorMinParamCount(kIndex)` = 1 (проверяет `validateOperatorDecl`).
  **⚠ Перегружаемый набор включает арифметику/битовые/унарные:** `+ - * / // %`, `.&. .|. .^. .<. .>>. .>.`,
  унарные `-`, `+` и `.~.` (dunder `_add_/_sub_/_mul_/_div_/_floordiv_/_mod_/_and_/_or_/_xor_/_shl_/_shr_/_lshr_/_neg_/_pos_/_invert_`),
  составное присваивание `+= -= *= /= //= %=` (dunder `_iadd_/_isub_/_imul_/_idiv_/_ifloordiv_/_imod_`; member —
  C++ `operator+=` мутирует получателя); `++`/`--` (dunder `_inc_/_dec_`) — member и свободные (свободная форма требует получатель-ссылку `T&`).
**⚠ `===`/`!==` (dunder `_eqexact_`/`_neexact_`) — обычные перегружаемые сравнения** (member+free,
  `Arity::kBinary`). Для встроенных скаляров семантика требует ОДИН канонический тип (без неявных числовых
  преобразований; `Int8 === Int32` — ошибка); для пользовательского типа вызывается объявленный dunder.
  C++-аналога нет → реализация — именованная функция (`target::cppOperatorImplName`; `cppOperatorHasCppForm`
  = false), инфиксный C++-глиф для скаляров — встроенный `==`/`!=` (`cppOperatorGlyph`).
  **⚠ Операторы реализуются ЕДИНООБРАЗНО через символьный идентификатор; `operator…` — только для C++-существующих:**
  языковая идентичность оператора — системное имя (dunder `_…_`), символ — сахар. Реализация user-оператора —
  именованная функция под СВОИМ dunder-именем (`trust::_add_` для свободной, `<Class>::_add_` для member;
  тело — единственный источник); для операторов, существующих в C++,
  добавляется ДЕЛЕГАТОР `operator<sym>`, тело которого вызывает реализацию (`trust::_add_`/`this->_add_`). Для отсутствующих в C++
  (`//`/`//=`/`===`/`!==`) `operator…` НЕ генерируется — только именованная реализация (`trust::<dunder>`, вызов напрямую).
  Отказ в перегружаемости с мотивировкой «нет C++-оператора» недопустим.
  Глифы совпадают по арности (`*` — унарный `_deref_` / бинарный `_mul_`; `-` — унарный `_neg_` /
  бинарный `_sub_`), поэтому поиск по символу — АРНОСТИ-зависимый (`findOperatorOfArity`/
  `functionNameOfSymbolOfArity`); `functionNameOfSymbol(symbol)` оставлен для не-коллизийных глифов.
  **⚠ Литерал глифа с двумя арностями даёт ОСНОВНУЮ запись** (`*`→`_deref_`, `-`→`_sub_`; первый в
  таблице) — вторую форму объявляют dunder-именем (`_mul_`/`_neg_`).
  Целевое C++-написание точечных глифов (`.&.`→`&`, `.~.`→`~`, `.>>.`→`>>`; `.>.` — нет C++-формы, именованная `trust::_lshr_`) — `cppOperatorName` (R37);
  инфиксный C++-глиф для встроенной эмиссии — `cppOperatorGlyph`. ЕДИНЫЙ источник обоих — X-macro-таблица
  `TRUST_CPP_OPERATOR_TABLE` (`target/facts/cpp_name.cpp`, R1/R37). Для операторов без C++-аналога
  (`//`/`//=`) `cppOperatorGlyph` пуст, `cppOperatorName` — dunder-имя (`_floordiv_`/`_ifloordiv_`, вызов `trust::…`).
- **⚠ Объявление оператора — ЕДИНООБРАЗНО системное имя, идентичность одна:** литерал
  `` `==` ``/`` `[]` `` (member) или dunder-аналог `_eq_`/`_getitem_` (free) — обе формы дают
  одну идентичность; прямых символов в грамматике нет. Неизвестное системное имя — ошибка
  конвертации, не «обычная функция».
- **⚠ Свободный оператор над НАТИВНЫМ типом — БЕЗ тела и на ВЕРХНЕМ уровне модуля типа:** резолв
  свободного оператора — по bare dunder-имени в скоупе (`SymbolTable::resolve`); оператор, вложенный в
  namespace-блок (`std:: { … }`), получает имя `ns::_eq_` и НЕ находится потребителем. Поэтому операторы
  `std::string` объявлены в `stdcpp/string.src` на верхнем уровне модуля. Тела-less free-оператор над
  нативным типом помечается нативной привязкой (`FuncDecl::m_bindsNativeCpp`) → кодоген не эмитит ни
  реализацию, ни делегатор; результат несёт `ResolvedUserOperator::native`, и вызов эмитится ИНФИКСОМ
  (C++20 переписывает `!=`/`<`/… из `==`/`<=>`; явный `operator!=(…)` не существует).

- **⚠ Нативный ссылочный параметр (`ref`/dependent, C++ `T&`) биндится в ранжировании по pointee**
  (lvalue→`T&`; единая точка — `overloadConversionRank`). Это позволяет СВОБОДНОМУ составному
  оператору (`+=`…, `_iadd_`…) получать изменяемую ссылку-получателя. Прочие виды
  (`ptr`/`rref`/умные) так НЕ биндятся.

- **⚠ Требования образца — ЕДИНЫЙ публичный проектор `memberRequirementsOfPattern(reg, pattern, relation)`:
  `kFields` → поля типа и его баз, `kIface*` → публичные МЕТОДЫ; литеральный образец
  (`RequirementTypeData`) возвращается как есть. Вид-специфичные функции (`bound_detail::fieldRequirementsOfType`,
  `bound_detail::memberRequirementsOfClass`) — внутренние. Второго вычисления требований нет (R1/R2):
  выражения, `boundViolationReason`, `boundViewOf` идут через проектор. Образец-КЛАСС в `~~` даёт требования
  к ПОЛЯМ (не к методам). Пустой образец ОПЕРАТОРА (`~~`/`~~~`/`<~`/`<~~`: `(,)`, тип без полей / без
  публичных методов) ДОПУСТИМ: нестрогие вакуумно истинны, строгие — «членов ровно нет». Иное — пустой
  СТРУКТУРНЫЙ образец-ГРАНИЦА (`<T ~~ …>`, `validateTypeSet`) — ошибка. `boundViewOf` возвращает вид
  на образец только для границы, у которой есть требования (иначе доступ к членам не гарантирован,
  «trust принял — C++ не собрал»). Требование метода СТРОГО по cv/static: `MethodTable::findMethodInfo`
  склонен вернуть одноимённый метод с ДРУГОЙ cv как fallback, поэтому предикат сверяет флаги точным
  совпадением (`structuralMismatchTo`). Структурная ветка набора может быть ЛИТЕРАЛЬНЫМ требованием
  (`RequirementTypeData`, поля): `boundViewOf` тогда возвращает требование (вид для поиска ПОЛЕЙ), а
  `structuralMismatch` берёт его члены напрямую.

- **⚠ Единый вычислитель отношений проверки типов — `evaluateTypeRelation`/`evaluateTypeRelationWithRequirements`**
  (`types/call`): статический ответ + `dynamicTypePossible`/`runtimeMayDiffer` + `patternRequirementsEmpty`.
  Выражения и `match` вызывают его, а не пересчитывают предикат. `typeRelationOfGlyph` — единственное
  отображение глифа в `TypeRelation` (оба enum передают spelling через `utils/operator_spelling.hpp`).
  `~~`/`~~~` — только compile-time (динамическая форма = Error); `<~`/`<~~` динамически требуют method-таблицы.

- **⚠ ДЕКЛАРАТИВНЫЕ УСЛОВИЯ ТЕЛА ШАБЛОНА (R59):** тело шаблона анализируется ОДИН раз с абстрактным
  параметром, поэтому `@[comptime@] ok := T <op> :P;` в теле record-шаблона — это УСЛОВИЕ на типовой
  параметр, а не разовое значение: при анализе тела его folds результат неверен для инстанциации.
  Факт хранится у владельца `types` (`TypeSystem::addTemplateCondition`, ключ — TypeId абстрактного
  шаблона, сброс в `reset()`), а проверяется в единой точке инстанцирования (`semantic/core/type_resolver`)
  единым вычислителем `evaluateTypeRelation`; нарушение → `SemanticArgumentDoesNotSatisfy` (fail-closed,
  не EXPECT, R56). `@[comptime@]`-КОНСТАНТА объявляется СТАТИЧЕСКИМ членом (`@::name`) — C++ `static
  constexpr` (компиляционная константа ТИПА); на НЕстатическом поле `@[comptime]` — ошибка (матрица:
  `kVar` включает `StaticMember`, `kField` НЕ добавлен). Второго хранилища условий нет (R1).

## Relations

- `types/func` (`FunctionIdentity`), `types/registry` (интернирование), `types/types.hpp`.
