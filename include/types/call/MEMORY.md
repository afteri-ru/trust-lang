# MEMORY.md

> scope: include/types/call (+ src/types)
> role: persistent-memory
> last_reviewed: 2026-12-24
> review_period: 30

## Architecture

Единый конвейер выбора вызова и сигнатур; публичный доступ — `types/call.hpp`. ВЫБОР —
`selectCallCandidate(const TypeReadModel&, span<OverloadCandidate>)` (READ-ONLY, без `StructuralInterner`);
`resolveCall(TypeWriteContext)` = селект + инстанцирование `effectiveSig` template-aware кандидата. Селект
без подстановки: шаблонная позиция (унификация прошла) → `kExact`, конкретная →
`overloadConversionRank`.

## Facts and invariants

- **⚠ Результат выбора — идентичность, а не позиция ([fact.no-ordinal-coupling]/[call.single-entity-and-axes]):** `OverloadCandidate::identity` (`DeclId`) → `OverloadResolution::chosenIdentity`; полей `chosenIndex`/`declIndex` нет — выбранный кандидат сопоставляется по идентичности (два объявления могут делить один `TypeId`). Конвейер семантики держит ОДИН контейнер кандидатов выбора (`std::vector<OverloadCandidate>`), привязки — по ключу `DeclId` (`std::map<DeclId, BoundCallArguments>`), восстановление `CallCandidate` (оси/владелец) — по `DeclId` из исходного набора.
- **⚠ Уровень предпочтения ([call.single-resolver]):** `OverloadPreference { kNormal, kSupersede }`; `kSupersede` —
  член типа, помеченный `@[supersede@]` (`CallableOverload::isSupersede`), побеждает заменяемый член
  (обычные члены и type-scope расширения ранжируются вместе как `kNormal`). Уровень предпочтения не
  хранится в результате: он читается из записи выбранного кандидата (единственный владелец факта).

- **⚠ Вывод из целевого типа (`expectedReturn`) и rank-хелперы:** `unifyTemplateSignature(...,
  expectedReturn)` делает фазу цели (`returnType ~ target`) до аргументной; привязки из цели помечены
  `TemplateDeduction::targetBoundParams` — голый параметр-аргумент проверяется конверсией
  (`overloadConversionRank`), не равенством, внутри конструкторов — строго. Ранжирование голой
  цель-связанной позиции — фактический ранг конверсии; `resolveCall` проверяет остаток ТОЛЬКО по
  параметрам объявленной сигнатуры (чужие параметры объемлющего generic-контекста не Unbound).
  `conversion_rank`/`overloadConversionRank`/`OverloadArgument`/`overloadArgumentRank` — в
  `argument_rank.hpp` (единый владелец; доступен `template_unify`).
- **⚠ Границы типового параметра ([type-param.bound-single-clause]):** проверка члена-ВОЗМОЖНОСТИ (`_lt_`/`_eq_`/`hash`) идёт через
  ЕДИНЫЙ capability-предикат `bound_detail::candidateSupportsCapabilityMember` (`template_bound.hpp`):
  встроенные типы классифицируются по группе (`comparison_match.hpp::typeIsBuiltinHashable`,
  `typeSatisfiesIntrinsicOperator` — допустимое [type.role-in-typeid] сравнение), объявленные — по `MethodTable`
  (`candidateSatisfiesOperator`). Второго правила нет. `kHashCapabilityMember = "hash"` — имя
  члена-возможности хешируемости. В C++ constraint (`structuralRequirementExpression`) члены-возможности
  НЕ переносятся (их наличие строит целевой контракт `std::hash`/`operator<`) — проекция не сужает trust.
- **⚠ ГРУППА-КОНЪЮНКЦИЯ в границе (`<T op (X, Y, …)>`, [type-param.bound-single-clause]):** ветка-набор несёт `conjuncts`
  (`TypeSetBranchData.conjuncts`) — кандидат обязан удовлетворить `root` И все `conjuncts` (ALL-pass,
  тем же `relation`), `boundViolationReason` проверяет их в одном проходе. Единого источника членов нет →
  `isUnionBoundParam`/`boundViewOf` трактуют ветку с конъюнктами как «нет доступа к членам» (как union).
  Одноэлементная группа нормализуется к обычной ветке (нет conjuncts). C++-проекция — AND внутри ветки с
  обязательным комментарием `/* trust-conjunction */`.

- **⚠ Один алгоритм выбора:** формы free/method/operator/`[]`/`()` отличаются только заполнением `arguments` и
  флагом `templateAware`.
- **⚠ Scope-aware границы ([call.scope-aware-bounds]) — провайдер в `template_bound.hpp`:** `types` владеет отношениями/требованиями; `BoundFreeExtensionProvider` (callbacks) отдаёт кандидатов свободных функций из лексической области объявления; `freeExtensionRequirementMatch` сверяет сигнатуру свободной функции (получатель — параметр 0) с требованием-методом по остальным параметрам/возврату. Провайдер живёт в `TemplateDeduction::freeExtensions` (прокидывается через `resolveCall`/`unifyTemplateSignature`); сам `resolveCall`/`selectCallCandidate`/semantic-обёртки требуют провайдер обязательным параметром (без `nullptr`-дефолта), без кеша вне области ([fact.owner]). Публичные `boundViolationReason`/`structuralMismatch*`/`templateParamBoundSatisfied`/`validateTemplateArgs`/`evaluateTypeRelation*` также требуют явный аргумент провайдера (`nullptr` — только осознанная type-keyed проверка без free-кандидатов). Инстанциация record/native-шаблона (`semantic/core/type_resolver`) получает definition-site провайдер через `TypeDescriptor::typeDeclaration` → `TypeResolution::declarationNodeOf` (условия тела шаблона — тем же провайдером); expression type-check planner (`type_check_planner`) — type-keyed `nullptr`.
- **⚠ Неявный объект member-формы — отдельный компонент ранжирования `ImplicitObject` ([call.single-resolver]):**
  `ImplicitObject{receiver, parameter}` (`present()`), НЕ `arguments[0]`: `arguments` всегда только
  объявленные параметры (с 0). Ранжирование — ведущий компонент: `receiver` против `parameter`
  (`rankedParameter()`; INVALID ⇒ `receiver` — exact). `methodOwner` (номинальный Record) даёт
  объявленный тип владельца (derived→base upcast); структурный builtin-контейнер / native-template-маркер
  / fallback — поверхность получателя (exact). Все member-формы (метод/оператор/`[]`/`()`/расширение)
  используют один `ImplicitObject`; отдельного member-only обхода/сдвига `arguments` нет.
  **⚠ Abstract-builtin owner:** `std::string`→`:std::basic_string`, `Array`→`:Array`, `Tensor`→`:Tensor` — derived→base
  widening в `overloadConversionRank` (через `BuiltinRegistry::abstractBuiltinOf`), поэтому ранжирование
  против владельца-абстракта жизнеспособно без обхода.
- **⚠ `OverloadCandidate::arguments` — записи `OverloadArgument{type,target,ranked}` ([fact.no-ordinal-coupling]):** единственный
  контейнер аргументов кандидата; `target` — тип параметра СЛОТА (в т.ч. при непоследовательных слотах
  named-binding), `ranked=false` — подставленный default (в conversion ranking C++ не участвует,
  в `rankedDeclaredArgTypes` входит для инстанцирования, но в `unifyTemplateSignature` слот исключается
  маской `deduceSlots`: иначе тип default-выражения конфликтует с выводом).
  Все кандидаты одного вызова имеют одинаковое число РАНЖИРУЕМЫХ компонент.
- **⚠ Template-aware MEMBER-кандидат — неявный объект:** у generic-оператора member-формы `arguments[0]` —
  получатель; унификация идёт по `arguments[1..]`, объект ранжируется отдельным компонентом, а в
  `instantiateCallSignature` передаётся срез без объекта (иначе сдвиг pack-позиции).
- **⚠ Один владелец производного правила — `function_type_match.hpp`:** арность вызова по
  сигнатуре — `signatureAcceptsArgCount(fd, provided[, minimumArgs])` (variadic/pack открывают
  хвост; `minimumArgs` — минимум явных позиций при опущенных default-слотах), форма сигнатуры —
  `signatureShapesEqual` + нормализация `normalizedShapeType` (оба написания void, `desugaredTypeId`).
  Ими пользуются `selectCallCandidate`, `unifyTemplateSignature`, структурные границы (`~~`/`<~~`)
  и семантика вызова (локальных дублей правила арности/сравнения формы нет).
- **⚠ Селекция READ-ONLY:** `selectCallCandidate` — только `TypeReadModel&`; `effectiveSig` строит только
  `resolveCall`. Вырожденный набор (одна сигнатура) идёт ТЕМ ЖЕ `resolveCall` (`makeSoleOutcome`),
  ручной сборки `OverloadResolution` нет ([call.single-resolver]).
- **⚠ `:Any` — КОНКРЕТНЫЙ тип:** `Any→Any` exact, `Any→concrete` not viable; цель `:Any` принимает
  любой тип (кроме closure), включая ссылочные (`shared<T>→Any`), и НЕ проходит через `refConversionRule`
  (иначе ref-таблица отбрасывает ref→value-`Any`); `INVALID`-аргумент остаётся Any-like. Bound-путь — тот же
  кандидат, не второй алгоритм.
- **⚠ `Optional<T>`-параметр:** принимает значение, конвертируемое во внутренний `T`
  (`f(a? : Int32)` ← `5`); exact/Any-правила проверяются раньше, затем рекурсивно ранг `T`.
- **⚠ Унификация нативной ссылки с VALUE-аргументом:** для `<T> f(x: @[reftype("ref")@] T)` шаблонный
  параметр выводится из `pointee` ПАРАМЕТРА против аргумента (C++ снимает ссылку аргумента при связывании
  lvalue→T&), симметрично `overloadConversionRank`. **`dependent` — ИСКЛЮЧЕНИЕ:** это маркер ЗАВИСИМОЙ ссылки
  (сама ссылка может лежать ВНУТРИ объекта, передаваемого ПО ЗНАЧЕНИЮ), а не нативный ссылочный вид — снятие
  ссылки было бы неверным.
- **⚠ Native single-signature операторы/методы НЕ обходятся:** `[]`, `()`, унарные/бинарные всегда проходят
  `resolveCall`; одиночная native free-функция также проходит общий финишер (вырожденный набор кандидатов):
  `CallSelection`/`effectiveSignature` материализуются всегда. Целевые C++-преобразования аргументов
  делегируются контракту (`nativeCall` в кодогене не эмитит trust-приведения), но выбор уже зафиксирован.
  Статические перегрузки native-класса — набор `CallableOverload` с фиксированным C++-именем (без trust-суффикса).
- **⚠ Методы — структурный `MethodKey` → `MethodInfo`:** ключ хранит имя-форму (`name` +
  `isConst`/`isStatic`); запись — `overloads` + `isNative` (C++-проекция, НЕ идентичность).
  trust-spelling разбирается один раз `methodKeyFromSpelling`. `addMethod` ДОБАВЛЯЕТ сигнатуру
  (C++-идентичный дубль — `EXPECT`); другой ключ с тем же именем+константностью — EXPECT «одна форма
  имени». `findMethodInfo` отдаёт `MethodRef` с `owner`/`isNative`; перегрузку выбирает `resolveCall`.
  `hasOwnMemberName` запрещает дубль-поля.
- **⚠ Совместимость значений функционального типа — `function_type_match.hpp`:** `functionValueTypesCompatible`
  сравнивает `FunctionTypeData` (возврат/параметры/variadic/trust-бит; контракт цели требует контракт
  источника) и нормализует оба канонических написания void (`INVALID` и TypeId `:Void`);
  `callableSignatureOf` — единое извлечение сигнатуры значения/pointee адреса функции; `isFunctionPointerDeclaratorType` — структурный предикат «тип рендерится как декларатор указателя/ссылки на функцию» (`Ret(*)(Args)`), по нему кодоген решает, ставить ли имя ВНУТРЬ декларатора (вложенный указатель в шаблонном аргументе — не декларатор). Конверсия
  адреса функции в значение (`std::function`) — в `overloadConversionRank` и `unifyTemplateType`;
  вторая реализация запрещена.
- **⚠ Closure-тип (generic-лямбда) — номинальный:** `ClosureTypeData{signature, DeclId}`; в
  `functionValueTypesCompatible` closure НЕ конвертируется в `:Function` (generic-сигнатура),
  closure↔closure — только тот же TypeId; `callableSignatureOf` closure НЕ отдаёт; closure→`:Any`
  запрещён. Кодоген: именованный closure-класс `__trust_lambda_<DeclId>` (без `auto`), значение —
  конструктор этого класса.
- **⚠ Производные факты записи `Callable` НЕ хранятся вторым полем ([fact.owner]/[fact.single-derivation]):** «сигнатура содержит типовые параметры» вычисляется `signatureHasTemplateParams(reg, signature)` (`types/call/method_signatures.hpp`), число обязательных параметров — `CallableParamInfo::requiredCount()`; в `CallableOverload` этих полей нет (единый владелец вычисления — `types`).
- **⚠ `CallableParamInfo` (имена/default) НЕ входят в `TypeKey`/C++-суффикс:** сигнатура — только типы
  параметров; `CallableOverload` (объявленная перегрузка) и `BuiltinOp` (встроенная операция) — два вида единой
  записи вызываемой сущности `Callable` ([call.single-entity-and-axes], один контейнер `CallableRegistry` с ключом `DeclId`;
  `CallableRegistry::Record` = `std::variant<CallableOverload, BuiltinOp>` — невалидное состояние
  невозможно типом; `update`/`replace` к builtin-записи — EXPECT). У `BuiltinOp` операция —
  payload-вариант `operation` (`IntrinsicId` | `RuntimeSymbolId`), вид — предикат `kind()`, payload —
  `intrinsic()`/`runtime()`;
  синтетические методы/конструкторы (tensor-методы с `signatureDependent`, call-operator значения,
  конструктор альтернативы `:Variant`) регистрируются как `CallableOverload`, а не `BuiltinOp`;
  понижение аргументов вызова (print/format/варargs-runtime) — `argumentLowering` записи `Callable`
  (аксессор `CallableRegistry::argumentLoweringOf`; кодоген и `fillCall` читают только его);
  `decl` (`DeclId`) — идентичность
  объявления/операции всегда (синтетические/builtin получают синтетический `DeclId` через единый владелец `location::syntheticDeclId`: детерминированный ключ `(ownerHash, discriminator)`, зарезервированный диапазон ordinal; `Context` состояния не держит, ad-hoc fallback-хэши запрещены),
  `binders`/`nativeCpp`/`forwardDeclared` — проекции объявления, `namespacePath`/`isConst` — форма свободной
  функции/члена. Живые записи — в `CallableRegistry` (ключ `DeclId`, [call.single-entity-and-axes]); `MethodInfo`/`Symbol`/`MethodRef`
  вторую копию полей не держат (`MethodRef::entries` — value-проекция запроса). **Проекции-ключи ([fact.owner]/[fact.ownership-model-completeness]):**
  `MethodKey::isConst`/`isStatic` — индексная форма поиска (владелец константности перегрузки —
  `CallableOverload::isConst`); `MethodInfo::isNative` — C++-проекция формы метода (native class/template
  или static-ключ), не identity и не второй владелец `CallableOverload::nativeCpp`. Ключ целевого C++-суффикса — отдельный факт target, не роль `decl`. Методы инстанса record-шаблона НЕ копируются энергично — материализуются on-demand при первом
  доступе и мемоизируются в `desc->methods`. Пустые метаданные = native/builtin. AST-узлы в `types` НЕ
  хранятся.
- **⚠ `CallableParamInfo::defaultsDecl` — только `DeclId` владельца default-выражений:** узел AST не
  хранится ([fact.owner]); адресация — `DeclNodeIndex` (`Context`). При завершении forward-объявления определением
  `decl_registry` переносит `defaultsDecl` forward-узла (владелец выражений), а не только `hasDefault`.
- **⚠ Единый конвертер целого литерала:** `0/1(+)`→Int8 (НЕ Bool), влезающий → минимальный знаковый Int,
  `>2^63` → BigInteger; Bool из `0/1` — ТОЛЬКО явная аннотация.
- **Продвижение арифметики — TypeId-aware, канонизирует алиасы:** `commonArithmeticType` всегда даёт знаковый
  Int32/Int64 для машинной арифметики (`isArithmeticGroup`); не-числовые операнды (символы/строки и пр.) →
  `INVALID_TYPE_ID`. Беззнаковый результат — только в `promoteSingleNumeric`.
- **⚠ Вывод инстанса нативного шаблона из конструктора — ЕДИНЫЙ вход `deduceNativeTemplateCtorInstance`**
  (`types/call/template_instance.hpp`, `Iterator(c)`/view-конструкторы): элемент источника — объявленный
  член-тип `value_type` (`iterableElementTypeOf`); хвостовые типовые параметры с дефолтами заполняются дефолтами
  либо берутся из типа-цели (`targetInstance`, `coerceTemplateCtor`); второй путь вывода ЗАПРЕЩЁН ([fact.owner]/[fact.single-derivation]).
- **Доступ к членам/индексации:** операторный тип — record | native class | native template instance;
  отсутствие — явная диагностика; словарный/`Any`/`Bool` fallback ЗАПРЕЩЁН.
- **⚠ Глиф оператора — ОДИН источник:** строки-символы заданы в `utils/operator_spelling.hpp`
  (`trust::spell`); `OperatorInfo` хранит только `symbol` (+dunder/arity/флаги). C++-написание
  (`operator<symbol>`) — целевой кодек `TargetContract::cppOperatorName` ([target.facts-owner]); число параметров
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
  Целевое C++-написание точечных глифов (`.&.`→`&`, `.~.`→`~`, `.>>.`→`>>`; `.>.` — нет C++-формы, именованная `trust::_lshr_`) — `cppOperatorName` ([target.facts-owner]);
  инфиксный C++-глиф для встроенной эмиссии — `cppOperatorGlyph`. ЕДИНЫЙ источник обоих — X-macro-таблица
  `TRUST_CPP_OPERATOR_TABLE` (`target/facts/cpp_name.cpp`, [fact.owner]/[target.facts-owner]). Для операторов без C++-аналога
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
  реализацию, ни делегатор; нативность вызов читает из объявления выбранной идентичности (`CallSelection::callee`), и вызов эмитится ИНФИКСОМ
  (C++20 переписывает `!=`/`<`/… из `==`/`<=>`; явный `operator!=(…)` не существует).

- **⚠ Нативный ссылочный параметр (`ref`/dependent, C++ `T&`) биндится в ранжировании по pointee**
  (lvalue→`T&`; единая точка — `overloadConversionRank`). Это позволяет СВОБОДНОМУ составному
  оператору (`+=`…, `_iadd_`…) получать изменяемую ссылку-получателя. Прочие виды
  (`ptr`/`rref`/умные) так НЕ биндятся.

- **⚠ Требования образца — ЕДИНЫЙ публичный проектор `memberRequirementsOfPattern(reg, pattern, relation)`:
  `kFields` → поля типа и его баз, `kIface*` → публичные МЕТОДЫ; литеральный образец
  (`RequirementTypeData`) возвращается как есть. Вид-специфичные функции (`bound_detail::fieldRequirementsOfType`,
  `bound_detail::memberRequirementsOfClass`) — внутренние. Второго вычисления требований нет ([fact.owner]/[fact.single-derivation]):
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

- **⚠ ДЕКЛАРАТИВНЫЕ УСЛОВИЯ ТЕЛА ШАБЛОНА ([type-param.bound-single-clause]):** тело шаблона анализируется ОДИН раз с абстрактным
  параметром, поэтому `@[comptime@] ok := T <op> :P;` в теле record-шаблона — это УСЛОВИЕ на типовой
  параметр, а не разовое значение: при анализе тела его folds результат неверен для инстанциации.
  Факт хранится у владельца `types` (`TypeSystem::addTemplateCondition`, ключ — TypeId абстрактного
  шаблона, сброс в `reset()`), а проверяется в единой точке инстанцирования (`semantic/core/type_resolver`)
  единым вычислителем `evaluateTypeRelation`; нарушение → `SemanticArgumentDoesNotSatisfy` (fail-closed,
  не EXPECT, [ice.only-unreachable]). `@[comptime@]`-КОНСТАНТА объявляется СТАТИЧЕСКИМ членом (`@::name`) — C++ `static
  constexpr` (компиляционная константа ТИПА); на НЕстатическом поле `@[comptime@]` — ошибка (матрица:
  `kVar` включает `StaticMember`, `kField` НЕ добавлен). Второго хранилища условий нет ([fact.owner]).

- **⚠ Адрес generic-функции — вывод из ЦЕЛЕВОЙ сигнатуры `deduceTemplateBindingsFromFunctionTarget`** (`template_unify.hpp`): `declaredSig ~ targetSig` (`unifyTemplateType`), все типовые параметры обязаны быть связаны, затем вызывающий подставляет и сверяет инстанцированную сигнатуру с целью `functionValueTypesCompatible` (закрывает не-generic позиции, которые `unifyTemplateType` пропускает, и `:Void`/`INVALID`). Типовой pack из `:Function<...>` не выводится (только явные аргументы). Явные аргументы `:f<...>` разбирает единый `semantic::bindExplicitTemplateArgs` (общий для вызова и адреса).

## Relations

- `types/func` (`FunctionIdentity`), `types/registry` (интернирование), `types/types.hpp`.
