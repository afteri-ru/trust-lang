# MEMORY.md

> scope: include/semantic/typer
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

`ExprTyper` — фасад над профильными типизаторами (Var, Call, MethodCall, Container, Binary, Ref); общий
доступ к сервисам драйвера и проверкам присваивания — `TyperBase`; `AccessResolver` — доступ к
полям/элементам. Перегрузка — единый `resolveCall` (`types/call.hpp`); привязка аргументов, приведения,
многоточие, наборы типов — отдельные зоны (`typer/call_binding`, `arg_casts`, `ellipsis`, `type_set`).
Конструирование значения-варианта `:Variant` — отдельная зона `typer/variant_access` (симметрично
`decl/variant_decl_analyzer`); единственный путь создания значения (R1).

## Facts and invariants
- **⚠ Конверсия `StrChar` → нативный класс (`std::filesystem::path(s)`/`:T(s)`) — семантическая (F3):**
  ЕДИНЫЙ помощник `semantic/typer/native_string_conversion.hpp::rejectStrCharNativeConstructor` закрывает
  оба пути (`ContainerTyper::analyzeDictLiteral` для `:T(x)` и `CallTyper` для `T(x)`); признак «узкий
  C++-класс строки» — целевой факт `target/cpp_string_class.hpp::isCppNarrowStringClass`.
  `StrChar` (`trust::TString<char>`) не `std::string` — `SemanticStringConversion` + note-рецепт
  `:std::string(s)`; цель `std::string` допускается, C++-stderr не пост-обрабатывается.
- **⚠ `resolvedTypeId` аннотации материализуется ОДИН раз (D4/R2):** `TypeResolution::recordTypeName`
  EXPECT-ит неизменность (повтор с иной identity — ICE), кэш входа — `resolveTypeRef`.
- **⚠ Операции ссылочных видов — запрос к таблице `types/type/ref_operation.hpp` (R64):**
  `ref_typer` берёт `kDeref`/`kAddressOfLvalue`/`kBindMutableRef` (lowering/диагностика; изменяемая привязка и
  `kBindMutableRefToConst`), `checkAssignmentNarrowing` — `refConversionRule`
  (`types/type/ref_conversion.hpp`), `AccessResolver` — `kMemberAccess`, `binary_typer` — `kWriteThrough`,
  `overloadConversionRank` — `refConversionRule` как viability аргументной позиции. Диагностический ключ → `ErrorId` — единственный маппинг `typer/ref_op_diag.hpp`.
  Собственные ветвления по `RefType` в этих проверках запрещены (R1/R2). `binary_typer` для `*r = ...` берёт
  диагностический ключ ячейки `kWriteThrough` (`kWriteNotAllowed`), константность цели проверяет отдельно.
  Lowering `& expr` материализован в `RefMakeExpr::m_lowering` (`kDependent`/`kWeak`/`kFunctionPointer`),
  кодоген ветвится только по нему (не по `RefType`).
- **⚠ `resolveTypeRef` fail-closed:** `nullopt` = «не разрешено, диагностики ещё нет» — потребитель ОБЯЗАН
  выдать диагностику (`SemanticTypeNot` + note о нетранзитивности импортов), а не подставлять
  `INVALID_TYPE_ID` (`ContainerTyper::resolveAnnotationWithDiagnostic`). Значение `INVALID_TYPE_ID` ВНУТРИ
  `optional` означает «причина уже диагностирована» — не дублировать. Кодоген не должен получать
  неразрешённую аннотацию (иначе ICE, R56/R62).
- **⚠ Конструктор record-класса разрешается ЕДИНЫМ резолвером:** `CallExpr` (`T(args)`) и типизированная
  конструкция `DictLiteralNode` (`:T(args)`) с объявленным конструктором проходят
  `resolveRecordConstructorSilent` (`semantic/typer/overload_call.hpp`): выбирается сигнатура,
  `DictLiteralNode::resolvedSignature`/`argCasts` (или `CallExpr::resolvedSignature` → `materializeArgCasts`)
  задают приведения аргументов, включая ковариантный `shared<D>→shared<B>`. Кодоген эмитит `T(args)`/`from_emplace`
  (не `checked_cast<T>(x)`); агрегатная инициализация без объявленного конструктора остаётся на C++.
- **⚠ `:T(args)` с конструктором = in-place `shared`:** `emitValueForTarget` для цели `shared` и
  конструкции-конструктора эмитит `from_emplace`/`from_emplace_as` (без временного объекта/копии при
  пользовательском деструкторе); для готового значения — `from_value`/`shared_wrap`.
- **⚠ Литерал вне диапазона цели — ошибка компиляции:** `intFitsTarget` (`typer/literal_annotation.hpp`)
  учитывает машинные целые/беззнаковые И семейства `Char` (Char знаковый 8-бит, Char8/16/32 беззнаковые;
  WChar/TChar платформозависимы — не судятся); `:Char(0xC3)` → `SemanticIntegerLiteralRange`.
- **⚠ `ref<T>` в аргументе/касте читается как ЗНАЧЕНИЕ:** `checkArgumentFamilyMismatch` и явный каст
  `analyzeDictLiteral` разворачивают `kRef` к pointee (единое правило с `overloadConversionRank`/
  `nativeRefOperandValue`), иначе `ref<StrChar>` ложно давал family mismatch; `dependent` не разворачивается.
- **⚠ `shared_from_this`/`weak_from_this` — интринсики класса с `@[enable_shared_from_this@]`:** вызов
  допустим только в методе такого класса, результат — `shared<Self>`/`weak<Self>` (`applyRefType`);
  кодоген эмитит `this->shared_from_this()/weak_from_this()`, класс наследует `trust::EnableSharedFromThis<C>`.
- **⚠ Handle-API ссылок (`shared`/`weak`):** `has_value^()`/`expired^()`/`reset()` объявлены в `stdlib/core/mem.src`
  на builtin-маркерах `SharedHandle`/`WeakHandle`; владелец методов — `memberOwnerBuiltinOf` по
  `typeRefOf` (политика/impl не входят: контракт единый, REFType.md §10 L2). `AccessResolver` пропускает
  member-call только если метод найден у владельца; члены pointee на ссылке запрещены (нужно `*`). `= _`
  на `weak`/`shared`/`unique` эмитит `.reset()`, на `Optional` — `std::nullopt`.
- **⚠ Объявленная конверсия по целевому типу `T(): T` у record/native-источника:** `:T(x)` вызывает член
  `T` (0 параметров, возврат = цель) — `DictLiteralNode::castConversionCall`; кодоген: нативный источник →
  `static_cast<CppTarget>(x)`, record → `(x).T()`. `Bool` — частный случай того же имени.

- **⚠ Нативная ссылка `ref` (`@[reftype("ref")@]`, C++ `T&`) — используется как ЗНАЧЕНИЕ (`kRef`):** доступ
  `r.field`/`r.m()`/`r[i]`, арифметика/сравнение (`r + 1`, `r == 0`) и передача `f(r)` — БЕЗ `*`;
  разыменование `*r`/`*^r` для `kRef` — **ошибка** (`SemanticNativeRefDeref` + fix-it «убрать `*`», `ref_typer`).
  `kRef`-операнд разворачивается к pointee в `BinaryTyper` (`unwrapNativeRefOperand`) и в позиции аргумента
  (`callArgTypes`/call_typer, `nativeRefOperandValue`). `dependent` — отдельная сущность (lifetime), к правилу
  НЕ относится. `with`-биндинг ссылочного вида без `*` — предупреждение `WithWithoutCapture` («копия без
  захвата», любой ссылочный вид; для `kRef` fix-it `*` НЕ предлагается).

- **⚠ Недоказуемый `~>` делится ПО ЗАМКНУТОСТИ иерархии:** `typeCastBinaryResult` — если отношение не
  доказано и НЕ `:Any`, то для ЗАМКНУТОЙ trust-иерархии (оба типа — trust record) это ошибка
  `SemanticCannotDynamically`, а если иерархия НЕПОЛНА (любая сторона — нативный `::-`-импорт
  (`isNativeClassType`/`isNativeTemplateType`) либо типовой параметр (`isTemplateParamType`, CRTP)) —
  предупреждение `DiagId::UnprovenDowncast` + runtime-`dynamic_cast` (`castDowncast`). Второго места
  решения «native/param» нет; проверка полиморфности источника сохраняется для обоих путей.

- **⚠ Явные типовые аргументы вызова — форма `:f<:T>(args)` через СИГИЛ `:`:** парсится грамматикой
  `tmpl_ctor` как префиксный `DictLiteralNode` (`m_type = IdentType(f<...>)`). Если имя резолвится в
  ФУНКЦИЮ (не тип), `ContainerTyper::analyzeDictLiteral` подставляет типовые аргументы в сигнатуру
  (вместо вывода), помечает узел `DictLiteralNode::m_explicitCalleeDecl`, кодоген эмитит `f<targs>(args)`.
  Отдельной грамматики/маркера нет (иначе конфликт `<` со сравнением).

- **⚠ Value-параметр шаблона (`<N:Int32>`) — значение, НЕ типовой параметр:** различение «value-параметр
  vs граница `T:Bound`» — ЕДИНЫЙ предикат `semantic::valueTemplateParamType` (`typer/template_param.*`):
  аннотация-ФУНДАМЕНТАЛЬНЫЙ встроенный скаляр (не алиас!) с группой kIntegers/kUnsigned/kNumbers/kLogical/
  kChars ⇒ значение; набор/класс/структура ⇒ типовой параметр с границей. **⚠ Алиас — это ГРАНИЦА, а не
  значение:** `:Integer`/`:Byte`/`:Double`/… (`registerBuiltinAlias`) desugar'ятся в скаляр, поэтому признак
  «value» требует `desugaredTypeId(id) == id` (не алиас); иначе существующий идиом числовой границы
  `<T:Integer>` → `std::integral<T>` ломается. Факт несёт `TemplateParam::isValueTemplateParam`
  (ставит `desugarTypeSetSignature`). Следствия: параметр НЕ интернируется как TemplateParam
  (`pushFuncTemplateParamScope`/`materializeResolvedTemplateArgs` его пропускают), НЕ проверяется на
  «использован в сигнатуре», в скоупе ТЕЛА регистрируется как ЗНАЧЕНИЕ своего типа
  (`FuncDeclAnalyzer::declareFuncParams`), а кодоген эмитит `template <int32_t N>`
  (`cppTemplateParams` через резолвер типа значения) и вызов `f<5>()`.

- **⚠ Авто-`@[inbounds@]` для `@[comptime@]`-коллекции:** `AccessResolver` при индексном доступе к
  `@[comptime@]`-переменной (`IdentName::resolvedDecl` → `VarDecl` с `attr::Comptime`) с КОНСТАНТНЫМ
  индексом, доказуемо лежащим в `[0, N)` (`arrayDimensions`), добавляет `attr::Inbounds`
  (`manual=false`) — кодоген эмитит прямой `[]` без проверки границ. Рантайм-индекс и явный
  `@[inbounds@]` не затрагиваются (проверка сохраняется, R52): снятие оправдано только статичностью и
  доказанной в-границах индекса.

- **⚠ «Написание литерала → базовый тип» — один публичный предикат:** `semantic/literal_type_name.hpp`
  (`literalTypeNameOfText`); AST-типизация `literalType` решает по kind, потребители без узла (LSP)
  читают тот же предикат. Второй классификации текста нет; согласованность путей — тест. Предикат покрывает
  raw-формы lexer'а (`R"`, `R'`, `u8R`/`U8R` → StrChar8, `uR`/`UR`, `LR`) и обычные префиксы.
- **⚠ Семейство `Char`/`Str<Element>` — часть идентичности в проверке присваивания:**
  `checkAssignmentNarrowing` (`typer_base`) отвергает присваивание между разными семействами одной
  группы (`Char`≠`Char16`, `StrChar`≠`StrChar16`, …) — неявных конверсий нет; явная — методы семейства
  (`toNarrow`/`toWide`/`toUtf8`/`toUtf16`/`toUtf32`, `c_str`). Арифметика над `kChars` в `binary_typer` — явная ошибка, а у строк есть
  встроенные операторы `+`/`*` (`+=`/`*=`) — `BinaryTyper::typeStringBinary` (конкатенация одного семейства;
  повторение строка×целое), прочие арифметические операторы над `kStrings` — ошибка
  (иначе `resultTypeBinary → INVALID` молча давал `Any`). Кросс-семейный АРГУМЕНТ вызова проверяет
  единый `checkArgumentFamilyMismatch` (`typer/arg_casts`) при разрешённой сигнатуре (методы/нативные
  перегрузки) и `typeNativeCall` для единственной нативной сигнатуры (там нет `resolvedSignature`).
  Предикат группы — `types/group.hpp::isCharStringFamilyGroup` (единственный для присваивания/аргумента).
  Прямой каст `:Str<Element>(s)` между семействами отвергается в `analyzeDictLiteral` (конверсия — методы;
  источник `:Any` разрешён — извлечение по тегу). **⚠ `[]=` (append) — ОБЪЯВЛЯЕМЫЙ оператор `_appenditem_`:**
  `typeAppendStmt` разрешает его ЕДИНЫМ `resolveUserOperator` (символ `[]=`/`spell::kAppend`, как `[]`→`_getitem_`);
  для строк объявленный `_appenditem_(s: Str<:Elem>)` требует ТОГО ЖЕ семейства (кросс-семейный RHS — ошибка).
- **⚠ `resolveUserOperator` — ЕДИНЫЙ резолвер ВСЕХ операторных форм** (`types/call`-резолвер +
  `semantic/typer/operator_resolve`): вход — символ+арность, операнды (получатель первым `operands[0]`),
  `postfix`, необязательные `CallFailureText`+`what` (форменные тексты `[]`/`()`),
  `MapperRange`. Member-only формы (`[]`/`()`, `allowFree=false`) разрешаются ПОЗИЦИОННО
  (объект НЕ ранжируется; у abstract-builtin `member->owner` ≠ конкретный получатель — `StrChar` и
  т.п.), member+free (бинарные/унарные/deref) — модель `arguments[0]=получатель` (C++
  [over.match.oper]). Guard: `любой операнд user-op-типа ИЛИ получатель имеет объявленный оператор`
  (builtin-контейнеры Array/Str/Tensor не user-op-типы, но идут тем же путём). Форменные неуспехи —
  единый `reportPositionalFailure` (`typer/overload_call`, общий с `resolveCallablePositional`).
  `resolveSubscriptOperatorAccess` (`[]`) и позиционная часть `typeCallOperator` (`()`) — точки входа
  этого резолвера.
- **⚠ `s[i]`/`a[i]` — ЕДИНЫЙ оператор `_getitem_`, НЕ dict-путь:** `Str`/`Array`/`Tensor` объявляют
  `_getitem_(i: Int64|UInt64): Elem := %seq_at|%at ...;` (проверяемый доступ: отрицательный индекс —
  от конца, границы проверяются; `trust::seq_at`); `AccessResolver::resolveObjectAccess`
  маршрутизирует `a[i]` через `resolveUserOperator` (арность `kIndex`, по реестру `_getitem_`),
  кодоген печатает форму из привязки (`trust::seq_at((obj), i)` / `(obj).at(i)`, R37); цели приведения
  индексов — единые `Binary::argCasts` (`materializeArgCasts`, как у call/deref).
  Тихих фоллбэков НЕТ: без загруженной реализации — явная ошибка «operator '[]' … is not available».
  `resolveArrayAccess` обслуживает ТОЛЬКО статический индекс `a.0`. Мульти-индекс тензора `t[i,j]` —
  ТОТ ЖЕ оператор (форма `(t).at(i, j, …)`); ранг и постоянные границы элемента проверяет тензорная
  зона `checkTensorElementIndices`. Срез тензора `t[a..b]` — полуоткрытый `[a,b)`, ОБСЛУЖИВАЕТСЯ ТЕМ ЖЕ
  единым `[]`-входом (`resolveSubscriptOperatorAccess`; число элементов — общий `rangeLiteralElementCount`).
  Расширенный индекс `t[..., i]`/`t[_, i]` (`...` — остальные оси, `_` — новая ось) разбирает ЕДИНЫЙ помощник
  `expandTensorIndex` (AST, общий с кодогеном); результат — под-тензор по оставшимся осям. Статическая проверка
  постоянного индекса — `reportStaticIndexOutOfRange` (границы по умолчанию).
- **⚠ Форма источника тензора/литерала — ЕДИНОЕ правило `semantic/typer/tensor_source_check.hpp`**
  (`inferTensorShapeFromNesting`, `stringLiteralElementCount`, `rangeLiteralElementCount`, `tensorSourceShapeError`): общий для ОБЕИХ
  поверхностей конверсии источник→тензор — присваивания (`TyperBase::checkAssignmentNarrowing`) и конструкции
  `:Tensor[dims](src)`. Несовпадение длины строки-литерала / формы dict-литерала со статической формой цели —
  ошибка компиляции; непрямоугольный вложенный dict-литерал — тоже ошибка. Второго места проверки размерности нет (R2).
- **⚠ Тензорные бинарные операции (`BinaryTyper::typeTensorBinary`):** арифметика `+ - * /` (⊗tensor, ⊗скаляр)
  сохраняет dtype, форма результата — `broadcastTensorShapes` (типы); сравнения `== != < <= > >=` (в т.ч. `===`/`!==`) и
  логические `&&`/`||` дают поэлементный `Tensor<Bool, broadcastShape>` (логика — только два Bool-тензора;
  `LogicalOp` с тензорным операндом маршрутизируется в тензорную зону ДО `typeLogicalBinary`). Несовместимые формы
  и разный dtype сравнения — явная диагностика.
- **⚠ Методы тензора с зависящей от формы сигнатурой — `AccessResolver::resolveTensorMethodCall`** (минует реестр
  методов): `sum/matmul/reshape` + поэлементные `abs/exp/log/sqrt/neg`, редукции `max/min/mean`, трансформации
  `transpose/flatten/squeeze/unsqueeze(axis)`, смена вида хранения `toSparse/toDense`. Кодоген эмитит `(obj).<name>(args)`
  (делегата нет). Форма результата выводится статически; неизвестная/динамическая форма — пустая. `exp/log/sqrt/mean` —
  только float-тензоры.
 **⚠ Срез `a[i..j]` (Array/Str) — отдельная форма (view `SeqView<Elem>`), НЕ через
  оператор `[]`:** `AccessResolver::resolveContainerSlice` (маршрут по предикату `isRangeIndexAccess` до
  операторного пути) строит инстанциацию native-шаблона `SeqView<Elem>` (`findType(type::SeqView)`);
  результат — не владеющий буфером view; кодоген — `trust::seq_slice((obj), start, stop)`.
  **⚠ Границы диапазона анализируются по ИСХОДНЫМ слотам `RangeExpr::m_body` ОБОИХ индексных узлов**
  (`analyzeSliceBoundaries`): `Binary::m_right` и `Binary::m_indices` — РАЗНЫЕ узлы-дубли первого
  индекса, обход (HIR) посещает ОБА; анализ только одного оставлял второй неразрешённым → ICE в
  HIR-верификаторе. `analyzeNode` может ЗАМЕНИТЬ узел — анализ копии-псевдонима потерял бы замену.
  Литерал коллекции (`resolveUnionType`, ненулевой узел-литерал) диагностирует смешение семейств той же
  группы; контекст enum/destructuring передаёт `nullptr` (правило не применяется), гетерогенность ГРУПП
  остаётся замкнутым variant (T2).
- **⚠ `materializeArgCasts`:** после ядра и ДО lowering заполняет `CallExpr`/`Binary::argCasts` по выбранной
  сигнатуре — кодоген только печатает. Для `Binary` — только `emitOperatorDispatch`. Второго вывода нет.
  Целью параметра `:Any` записывается САМ тип `Any` (не INVALID): кодоген конструирует носитель с точным
  trust-тегом значения — C++-приведение тег не выражает; INVALID — только Auto/неразрешённый вызов.
- **Обход type-графа — ЕДИНЫЙ исчерпывающий** (`types/types.hpp`): перечень type-полей не дублируется по
  потребителям; списковость pack'а — из ВИДА РОДИТЕЛЯ, не из поля.
- **Enum:** члены сравниваются по значению, но type-safe (`Weight.ZERO == 0` нельзя); Enum — единый тип у
  членов, Variant — каждый член своего типа.
- **Тип переменной — монотонное расширение** (`x := expr` — тип из инициализатора, join по присвоениям);
  невозможный вывод — явно `std::any`. Голый тип-имя справа в `:=` — ошибка (тип через `::=`).
  **⚠ Несовместимые категории в одной переменной/поле (число ↔ строка) ПО УМОЛЧАНИЮ → Error
  (смена группы — НЕ разрешённое авто-расширение): auto-variant (`std::variant`) включается только
  через `-Wwiden-variant=warning`;** открытое множество (есть `Any`/нетипизированный источник) → прежняя
  ошибка с требованием `:Any`. Путь вывода переменной и ПОЛЯ ЕДИН (финальный тип поля материализуется
  во ВЛАДЕЛЬЦА-форму, `record_decl_analyzer`).
  Владелец сведения — `closedUnionOf(..., kRepresentableTypes)` (types): сведение ТОЛЬКО арифметики;
  иерархия записей НЕ сводится к базе (by-value копия срезала бы значение) — замкнутый, но невыразимый
  набор даёт ОТДЕЛЬНУЮ диагностику «нужна аннотация», не «набор не замкнут». **⚠ Финальный тип выводимой цели материализуется
  на ВСЕ её сайты простой записи** (отложенный перестамп `Binary::lhsType` при расширении —
  `recordInferredWriteSite`/`widenInferredTarget`); без этого кодоген видел бы у ранних записей
  до-widening тип и не выбирал альтернативу variant (R47).
- **⚠ Наборы типов (`:A + :B`, исключения `-`) — валидация комбинаций + разворот параметра:** ведущий `-`;
  `-` лишь для подтипа начального типа; дубль корня; пересечение головных типов (обязаны быть из разных
  цепочек). Составной (шаблонный) член (`vector<Int32>`) допустим: резолвится в identity; набор-ЗНАЧЕНИЕ
  с составной альтернативой материализуется в `std::variant<...>`, а контейнерный литерал-инициализатор
  коэрцируется к КОНТЕЙНЕРНОЙ ветке набора (`coerceArrayInitToTarget`). Набор в параметре СВОБОДНОЙ функции
  разворачивается в скрытый типовой параметр с границей-набором (`desugarTypeSetSignature`; ≡ `<T:combi> f(x:T)`),
  вызов разрешается членством аргумента. Набор в параметре МЕТОДА тоже поддержан: скрытый типовой
  параметр добавляется к параметрам метода, а вызов метода с типовыми параметрами резолвится УНИФИКАЦИЕЙ
  (`resolveCallOverloadWithTemplates` в `method_call_typer`), как у свободных generic-функций.
  Набор в ПОЗИЦИИ ВОЗВРАТА: если его тип СОВПАДАЕТ с набором-параметром (позиционное сопоставление),
  тип возврата — сам скрытый типовой параметр `T` (не `std::variant`; инстанциация подставляет тип
  аргумента); иначе — замкнутый набор-значение (`std::variant`).
- **⚠ Связка границы = вид предиката:** `<T:X>` и `<T ~ :X>` дают ОДИН TypeId (синоним, номинал),
  `<~ :X`/`<~~ :X` — ИНТЕРФЕЙСНАЯ граница (все/ровно публичные методы образца), `~~ ( … )`/`~~ :X` —
  ПОЛЕВАЯ; `~~~` в наборе/границе — ошибка. Объединение веток
  разрешено, но члены через границу видны только при ЕДИНСТВЕННОЙ ветке (иначе «cannot access members
  through a union bound»); в наборе-ТИПЕ (`Name ::= …`) структурная ветка ДОПУСТИМА и означает
  интерфейс (набор с одной `~~`-ветвью в позиции параметра разворачивается в скрытый типовой параметр с
  этой границей; в позиции значения — явная ошибка «no C++ representation»). Проверка границы — ОДНА
  функция `boundViolationReason` (`nullopt` = членство выполнено); из неё же берётся ТЕКСТ причины для
  диагностики вызова (какого члена не хватает), `templateParamBoundSatisfied` = отсутствие причины.
- **⚠ Проверки = предмет × сила:** `~` — номинал (наследование, владелец `isSubtypeOf`); `~~`/`~~~` —
  ПОЛЯ (есть все / ровно); `<~`/`<~~` — ИНТЕРФЕЙС по классу-образцу (все методы / ровно методы). `~~`/`~~~`
  с литералом — требования к ПОЛЯМ (`name` — «есть», `name: Type` — точный тип). Утиный субъект НЕ
  выводится из вида RHS: поля — полевая семья, методы — интерфейсная. `<~` — с ПРИВЕДЕНИЕМ типов
  (возврат ковариантен, параметры контравариантны), `<~~` — точные сигнатуры; строгая форма — равенство
  наборов членов (`memberSetSatisfiesStrict`, wildcard «поле без типа»).
  **⚠ `~~`/`~~~` — только compile-time:** на полиморфном/стёртом/неизвестном типе — Error (рантайм-полей
  нет). `<~`/`<~~` статически — по `MethodTable`; динамически — только при наличии method-таблицы, иначе Error.
  `~` на полиморфном/native типе — runtime (`trust::typeMatches<T>`), на `:Any` — по ЗАПИСАННОМУ trust-тегу
  носителя (`anyTypeMatches(value, TypeId)`: подтип trust-типа без RTTI), а для стёртого тега — точечный
  `anyTypeMatches<T>`/подтип `nominalMatches` (динамический `typeid`); сопровождается отключаемым
  `-Wdynamic-type-check`; `-fno-runtime-type-info` запрещает динамическую форму. `<~`/`<~~` динамически —
  `trust::interfaceMatches` по сгенерированной method-таблице (номинальные trust-типы и `:Any`);
  `-fno-method-tables` запрещает. Строковое имя типа — opt-in `-freflection` (`nominalMatches`/
  `interfaceMatchesByName`), иначе Error.
- **⚠ Динамический каст `~>` — от ЛЮБОГО типа (не только `:Any`/`ptr`):** результат — тип-цель (не `Bool`).
  Ссылочный источник сравнивается по POINTEE (ЛЮБОЙ ref-вид, не только `kPtr`). Upcast/identity
  (`isSubtypeOf(src, target)`) → `Binary::m_castStatic=true` (кодоген `static_cast`); downcast
  (`isSubtypeOf(target, srcPointee)` — refDown, либо `valueDown` для значения) → `Binary::m_castDowncast`
  (`dynamic_cast<T*>` для `ptr`, иначе `dynamic_cast<T&>` → значение `T`); источник `:Any` — runtime
  `anyTypeMatches`+`getAs` (провал→`Error`). Вид ссылки РЕЗУЛЬТАТА сохраняет только `ptr` (`T*`);
  прочие источники дают ЗНАЧЕНИЕ `T`. `Binary::m_castTarget`/`m_castStatic`/`m_castDowncast` — семантика
  единственный писатель, кодоген только читает. **⚠ Identity — static, а не dynamic:** `Derived&` даёт
  `refUp && refDown` ОДНОВРЕМЕННО, поэтому `m_castDowncast = (refDown||valueDown) && !m_castStatic`
  (иначе `const Derived& ~> :Derived` ошибочно шёл бы в `dynamic_cast<Derived*>`). Несвязанные наследованием
  типы (ни upcast, ни downcast, не `:Any`) — ошибка компиляции. `~>?` (CastSafe) → `Optional<T>` (значение
  или пусто); статически доказанный случай — непустой Optional.
  Не путать с `~` (Bool-проверка) и `~~`/`<~`
  (структурные проверки членов — НЕ каст). **`:T(x)` (type-call) для `:Any`→class/record ЗАПРЕЩЁН**
  (номинальный каст — только `~>`/`~>?`); numeric/string-конверсии и `:T(dict)`-конструктор — НЕ каст,
  остаются (проверка в `container_typer::analyzeDictLiteral`).
- **⚠ Единый планировщик `semantic/core/type_check_planner`:** `planTypeCheck` — ОДНО решение
  «статика/рантайм» для выражений и `match` (включая `Any`-кандидата и capability-флаги). Отношение
  берётся из `typeRelationOfGlyph` (`types/call`); второго switch по глифам нет. `TypeCheckPlan.pattern` —
  канонический TypeId; `NominalRuntimeMode` различает dynamic-cast / Any-exact / Any-descriptor / Any-presence.
- **⚠ Литеральный образец-ГРАНИЦА (`<T ~~ ( n: Int32, )>`) — те же требования к ПОЛЯМ**, что и в выражении,
  но интернируется в `RequirementTypeData` (ветка набора: `TypeSetBranchData.root` = id требования).
  Роль образца ставит name resolution (как для `~~`-выражения); `parseTypeSetMembers` распознаёт член-
  `DictLiteral`; `boundViewOf` для такой ветки возвращает САМО требование (поиск полей), кодоген —
  `requires(T p) { { p.n } -> ... }`.
- **⚠ `isCompoundAssignOp` — ЯВНЫЙ список `op=` , НЕ по суффиксу `=`** (иначе `==`/`<=` трактовались бы как
  составные и расширяли тип LHS до Bool).
- **⚠ Контроль переполнения — классификация в семантике (`Binary::m_overflowCheck`):** `typeBinaryResult`
  решает для `+ - *`/`+= -= *=`, возможна ли детекция (знаковые машинные целые), пишет `optional<bool>`;
  unsigned wrap/BigInteger/Rational/не-целые → `false`, вне класса → `nullopt`.
- **Bool в арифметике запрещён** (`+ - *`, `+=…`, `++`/`--`); `true`/`false` = `1:Bool`/`0:Bool`, литералы 0/1 — Int8.
- **⚠ `&&`/`||` — только `Bool`-операнды** (truthiness нет); результат `Bool`. XOR для `Bool` — `a != b`.
  **⚠ `!x` — логическое приведение к `Bool`:** операнд приводится к логическому значению, затем инвертируется;
  `!!x` = само логическое значение (`Bool`). Формы: `Bool` — identity; число/символ — «не ноль»; строка —
  непустота; `Optional` — наличие; `:Any` — runtime `trust::anyToBool`; пользовательский тип — объявленная
  конверсия `Bool(): Bool` (member, без параметров). Форма материализуется семантикой в `Binary::m_logicalConversion`.
- **⚠ Строгое равенство `===`/`!==` — «один канонический тип» в `typeBinaryResult`:** для встроенных
  скаляров (нет user-перегрузки) десугаренные типы операндов обязаны СОВПАДАТЬ — неявных числовых
  преобразований нет (`Int8 === Int32` — ошибка); при равенстве — обычный путь `Eq/Ne` (C++ `==`/`!=`).
  Для user-типа резолвится объявленный `_eqexact_`/`_neexact_` (`resolveUserOperator`, как `==`).
  `match` `ValueExact` синтезирует `BinaryOp::EqExact` (тот же путь).
- **⚠ Битовые и `//` — только целые операнды:** бинарные `.&. .|. .^. .<. .>>. .>.` и `//`/`//=` при
  float-подобном операнде (kNumbers/BFloat/Complex) — ошибка компиляции (иначе C++ `double & double`
  / усечение `//`); Bool/AP/символы/строки/`:Any`/тензор обрабатываются своими ветками выше.
- **⚠ Совместимость операндов сравнения — единый `types/call/comparison_match.hpp::comparisonOperandsCompatible`:** встроенные скаляры сравнимы только
  внутри числового/Bool семейства либо при СОВПАДЕНИИ типа (число vs строка — Trust-ошибка, а не C++);
  структурные/placeholder-типы не судятся; пользовательские — через `resolveUserOperator`. Типизатор
  (`typeBinaryResult`) лишь вызывает это отношение и диагностирует; второго вычисления нет (R2).
  Value-шаблоны `match` проверяются тем же путём (`NameResolutionPass::analyzeMatchPatterns` синтезирует `==`).
- **⚠ `Optional<T>`:** маркер `x?` — syntactic sugar; `Optional<T> ← T` разрешено рекурсивно по внутреннему
  типу, `T ← Optional<T>` и `Optional<T> ← Optional<U>` (`T != U`) — ошибки. `x? := _` — deferred-вывод
  внутреннего типа; `x? := someOptional` — диагностика.
  **⚠ Параметр `a? : T`** оборачивается в `Optional<T>` в `FuncDeclAnalyzer::declareFuncParams` (тип СИМВОЛА
  в теле), не только в `buildFuncType`; `_`/`none` в позиции optional-аргумента кодоген эмитит как
  `std::nullopt` (`isOptionalCppTarget`, emit_common).
- **Константность:** `^` — `QualType::isConst()` (type-state, не identity); `@[const@]` — type-level const.
  Поле записи хранит объявленный `QualType` → const-поле типизируется как const, запись в него — ошибка.
- **Сужение** — только в явно-типизированную цель по ширине (inferred-цели — нет). Цель-ссылка + значение ок
  (обёртка), weak из значения — ошибка; источник-ссылка → цель-значение — ошибка; обе ссылки — оси/pointee совпадают.
- **⚠ `literal :Type` — ЕДИНЫЙ решатель** всех путей (выбор типа + причина) БЕЗ диагностики и БЕЗ fallback
  (невалидный → INVALID). ЕДИНСТВЕННЫЙ репортёр — `typeExpr`; провизионные читатели решают им же, но не репортят.
- **⚠ Generic-функции/МЕТОДЫ/шаблонный native-import:** типовые параметры активируются в
  `TypeResolution::m_templateParamScopes` (НЕ SymbolTable) до `analyzeFuncDecl`/регистрации метода —
  ЕДИНЫМ `pushFuncTemplateParamScope(FuncDecl)` (парная — `popTemplateParamScope`); `resolveTypeRef`
  сначала смотрит этот стек. Type-packs `<T...>` — один trailing; pack-значение в теле запрещено; в возврате
  — только списковый контекст. Non-trailing/zip/pack в class-шаблонах — явные ошибки.
- **⚠ нетипизированная локальная `x := _;` — монотонный вывод по записям:** несовместимая категория → Error
  с требованием `x:Any := _`; без записей/использований → Error «cannot infer type» при выходе скоупа (НЕ
  `-Wunused-variable`); нелокальная untyped `:= _` → Error «requires an explicit type».
- **⚠ Перегрузка — ЕДИНЫЙ резолвер; применяется ВСЕГДА**, в т.ч. при единственной сигнатуре. Результат —
  `CallExpr::resolvedSignature` (ЭФФЕКТИВНАЯ; ставится и для МЕТОДОВ — иначе не материализуется `argCasts`).
  Через `argCasts` фиксируются приведения аргументов к объявленным типам (C++-имя = trust-имя).
  Повторный резолв по имени запрещён.
  **⚠ Факт «выбранный оператор» — ОДНА структура `ResolvedOperator{signature, form, namespacePath}` на узле**
  (`Binary`/`CallExpr`/`RefTakeExpr`), писатель — единый `applyResolvedOperator` (R1/R2); `signature` ставится
  ВСЕГДА (в т.ч. единственная сигнатура, `typeUserOperator`/`typeIncDec`/`[]`/`()`/`*`). Кодоген только читает
  `resolvedOperator.form` (единый explicit-dispatch: `emitOperatorDispatch`, `emitIncDec`, call/index/deref) —
  перепроверка «пользовательский ли оператор» в кодогене запрещена (R1/R2): иначе built-in путь (`//`/`%` →
  проверка делителя; C++-выбор `operator…`) был бы ошибочно применён к пользовательскому оператору.
  `overloadConversionRank` зеркалит неявные C++-конверсии; `INVALID` и параметр `:Any` = низший ранг;
  `Any→Any` exact, `Any→concrete` not viable.
- **⚠ Ранжирование односимвольного литерала `Char`/`StrChar` (`overloadArgumentRank`):** для аргумента —
  строкового ЛИТЕРАЛА длины 1 (`OverloadArgument::charLiteralElement` = его элемент-тип, пишет
  `callArgCharLiterals`/`singleCharLiteralElementOfArg`) цель-`Char` СВОЕЙ семьи считается ТОЧНОЙ
  (`kExact`); его же строковая цель уже `kExact` (литерал — `StrChar`). Итог: при ЕДИНСТВЕННОЙ перегрузке
  неоднозначности нет (`f("Z")`→`Char`, `g("Z")`→`StrChar`); при наличии ОБЕИХ перегрузок выбор
  НЕОДНОЗНАЧЕН — **явная ошибка** (`call to overloaded … is ambiguous`), а НЕ «тихий» каст. Длина >1 флага
  не ставит (`StrChar`). Тип аргумента НЕ меняется. То же правило применено к конструкторам
  (`resolveConstructorCall` / `resolveRecordConstructorSilent`): ctor-набор резолвится для всех
  позиционных вызовов record-класса (с сохранением диагностики неоднозначности и fix-it на
  односимвольном литерале); прочие (агрегатная инициализация) остаются на разрешении C++.
- **⚠ Нативные (`%`) вызовы:** для метода анализатор проверяет арность/типы; для НАБОРА перегрузок выбирает
  сигнатуру; для единственной конверсию делает C++. Имя нативного символа НЕ манглируется; перегрузка
  C-символа (`extern "C"`) — запрещена, C++-имя (`%lib::f`) — перегружается.
- **⚠ Привязка аргументов (`typer/call_binding`):** позиционные/именованные (`.name=`) раскладываются по
  `CallableParamInfo`; все кандидаты ранжируются ЕДИНЫМ `resolveCall`; результат — `CallExpr::boundArgs` в
  порядке параметров. Опущенный слот с default заполняется выражением объявления (полная арность; именованные —
  в любом порядке, пропуск default в середине допустим). Generic: binding выполняется ДО унификации шаблонов
  (одна сигнатура; overloaded generic — явная диагностика). Default со ссылкой на параметр, named у
  native/конструктора — явные ошибки.
  **⚠ Default-значения не входят в функциональный тип:** через `std::function`/вызов значения требуется
  полная арность; опущенные default допустимы только при немедленном inline-вызове `( lambda )(args)`
  (проверка обоих путей — `checkFunctionValueCall`).
- **⚠ Два РАЗНЫХ кейса многоточия:** (1) вариативный прототип `f(...)` кодируется
  `FunctionTypeData::variadicType` (=Any), НЕ лишним параметром; (2) разворот в АРГУМЕНТАХ — capacity-driven
  материализация (`typer/ellipsis`), нужна КОНКРЕТНАЯ сигнатура → только при ЕДИНСТВЕННОЙ (иначе ошибка).
- **⚠ Замыкающее многоточие (Fill/Repeat/Spread) — ЕДИНЫЙ примитив** для аргументов вызова и элементов
  массива. Fill/Repeat семантика МАТЕРИАЛИЗУЕТ (capacity из типа-цели/paramTypes), кодоген многоточия НЕ
  знает; Spread не материализуется — диагностика пост-проходом. ⚠ аргументы метода анализируются ОТДЕЛЬНО
  (ранний return MemberAccess); диагностика «diagnose-then-discard» (без каскада).
- **⚠ Эффективные сигнатуры набора — `effectiveMethodSignatures`:** подставляет T→Elem для Range/Array/Tensor
  и типовые аргументы native-template, СОХРАНЯЯ порядок (индекс выровнен с набором) — на этом держится
  C++-суффикс по `chosenIndex`. `INVALID` в позиции — инстанциация невозможна, диагностирует вызывающий.
- **⚠ Валидация операторов — единая `validateOperatorDecl`:** из `analyzeFuncDecl` (СВОБОДНЫЕ),
  `record_decl_analyzer`, `class_decl_analyzer` — у членов иначе объявление принималось бы МОЛЧА. Форма
  member/free — `insideTypeBody()`. Дубликат — по ЭФФЕКТИВНОЙ сигнатуре; postfix dummy — ровно `Int32`;
  свободный оператор обязан иметь ≥1 параметр пользовательского типа. **⚠ Свободный СОСТАВНОЙ оператор
  (`+=`…): получатель (1-й параметр) обязан быть изменяемой ссылкой** (`@[reftype("ref")@]`→`T&`), иначе
  мутация теряется (тихий no-op) — явная ошибка (модель C++/Swift). **Свободные `++`/`--`** (dunder `_inc_`/`_dec_`) поддержаны и тоже требуют получатель-ссылку (C++ free `operator++(T&)`/`operator++(T&, int)`). Регистрация — `m_isOperator` ⟺ имя
  зарегистрировано; «неизвестное системное имя» отсекает `validateReservedFuncName` (в `validateOperatorDecl`
  повторной проверки имени нет).
- **⚠ `resolveUserOperator` — единая точка ДО numeric/ref-веток:** вход — операнды в ИСХОДНОМ порядке, postfix
  (dummy `Int32`). member + free → ОДИН набор кандидатов (member несёт неявный object-параметр), ранжируются
  одной шкалой (C++ [over.match.oper]). Guard — ЛЮБОЙ операнд пользовательского типа (`5 == p` законен).
  Dunder оператора ищется по СИМВОЛУ И АРНОСТИ (арность выводится из числа операндов; `++`/`--` — свой класс):
  различает совпадающие глифы (`*` mul/deref, `-` sub/neg).
  **Generic-оператор (собственные `<T>`):** кандидат template-aware; `signature`/`returnType` — ЭФФЕКТИВНЫЕ
  (инстанцированные) и кладутся в `resolvedOperator` (единый explicit-dispatch). Свободный
  generic-оператор требует границы-пользовательского типа (`boundViewOf`, модульная изоляция); пак в
  объявлении оператора — ошибка; `[]`/`()` разрешаются template-aware вариантом `resolveCallablePositional`.
- **⚠ Generic-лямбда/closure:** вызов значения идёт по сигнатуре closure-типа
  (`ClosureTypeData::signature`); generic (TemplateParam-вхождения) — template-aware
  `typeGenericCallable`, иначе `checkFunctionValueCall`; closure НЕ конвертируется в `:Function` при
  generic-сигнатуре (иные closure-типы несовместимы номинально).
- **⚠ Регистрация/резолв операторов:** member-оператор живёт ТОЛЬКО в таблице методов под dunder-именем;
  `analyzeFuncDecl` имя в скоупе НЕ регистрирует (иначе `resolve("_eq_")` внутри класса путал его со
  свободным → ложный ambiguous); свободный оператор — обычная функция; отдельной таблицы операторов НЕТ.
  ⚠ **Свободный оператор живёт в модуле типа одного из операндов** (нет синтаксиса модульной квалификации);
  кодоген изолирует его namespace'ом модуля. `a(args)`/`a[i]` → `_call_`/`_getitem_` (без него — ошибка).
- **⚠ Native single-signature операторы/методы НЕ обходятся:** всегда проходят единый конвейер; C++-делегация —
  только native free c C-linkage и единственной сигнатурой. Статические перегрузки native-класса — набор
  сигнатур, C++-имя фиксировано.
- **⚠ Унарный оператор: member/free разрешаются РАЗДЕЛЬНО** — обе жизнеспособные формы → явный ambiguous;
  ранги между формами не сравниваются (у member неявный `this` не входит в `arguments`).
- **⚠ const-форма метода — отдельный ключ `^`:** нет const-формы → возвращается не-const вариант;
  const-correctness вызовов не проверяется.
- **⚠ C++-вставка `{% ... %}`:** `RawText::embedNames` заполняет семантика; кодоген конвертирует маркер через
  trust-namespace имени. `$`-локальные не квалифицируются.

- **⚠ Диапазон `a..b[..step]` — упорядоченная арифметика + дефолтный шаг `+1`:** (`types/call/promotion.hpp`: `commonArithmeticType`/`arbitraryPrecisionArithmeticType`, владелец `ContainerTyper::analyzeRangeExpr`): целые, вещественные (Float16→Float32), Rational, BigInteger; Bool изолированно — Bool, Bool с числами — НЕСОВМЕСТИМОСТЬ. `:Any`/комплексные/нечисловые — ОШИБКА (нужен полный порядок; `range.hpp` — `static_assert` на arithmetic). **Дефолтный шаг ВСЕГДА `+1`**: обратный диапазон — только явным отрицательным шагом; литеральные `start>stop` без шага — `-Wempty-range` (Error по умолчанию), рантайм — пусто. Число элементов: runtime `Range::count()` (в `range.hpp`) и статическая оценка `rangeLiteralElementCount` (в `tensor_source_check.hpp`): статически — по группе литералов: целые → `uint64`, вещественные → `double` (допуск 1e-9, как `floatCount_`), Rational → `trust::Rational` (та же арифметика, что `Range<Rational>::count`); переменные/унарный шаг/смешение → `nullopt` (runtime reshape). Компилятор использует `trust::Rational`/`BigInteger` из `stdlib/core/builtin` (ребро `semantic->stdlib` объявлено в манифесте; GMP линкуется как внешняя либа). Не вводить второй вывод элементного типа/числа позиций внутри одной зоны.

- **⚠ Статические члены (метод и данные) trust-класса — канон адресации `Type::name`, точечная `Type.name` диагностируется `-Wstatic-member-as-field`:** данные-`Type.CONST` резолвит единый `access_resolver` ДО поиска поля (`findStaticMethod` → тип из returnType, `lhsType` = владелец); вызов статического метода `Type.name(...)` — `method_call_typer` (`findStaticMethodInfo`). Адресация `Type::name` вне тела типа требует глобальной регистрации символа статического члена (`record_decl_analyzer` → `declareGlobal`, как у нативного класса). Кодоген эмитит `<Cpp>::<member>`; статический метод в теле класса — `static` + баре-имя.

- **⚠ Формат-вызов литерала/строкового значения (`CallTyper`):** callee-литерал `StrChar`/`StrWChar` —
  способ (printf/format) по содержимому или явному `@[format("printf")@]`/`@[format@]` на литерале; выбранный способ —
  атрибут `attr::Format` на `CallExpr` (аргумент `"printf"` — printf-стиль, без аргументов — std::format);
  пересчитанная format-строка (named→позиционные индексы `{N}`) —
  `CallExpr::formatString` (единственный факт для кодогена; `emitFormatCall` печатает его как есть).
  Строковое ЗНАЧЕНИЕ-формат `fmt(args...)` (StrChar/StrWChar) → динамический format:
  атрибут `attr::Format` без аргументов + кодоген `trust::formatDynamic`; именованные аргументы для
  runtime-строки — ошибка. Атрибут `@[format("printf")@]`/`@[format(1,2)@]` на объявлении — явный контракт.
- **⚠ Доступ к члену строкового литерала (`"ab".size()`):** литерал материализуется в typed-строку
  в `member_emit`; `CallTyper` для литерал-вызова проверяет формат и материализует способ.

- **⚠ Target-directed коллекционные литералы — `array_literal_target.hpp` + `ContainerTyper::coerceArrayInitToTarget`:**
  единое правило совместимости `arrayLiteralTargetCompatible`/`arrayElementValueCompatible` (форма + элементы)
  используется и материализатором (пишет типы литерала/элементов, диагностирует), и ранжированием перегрузок
  (`adaptedCandidateArgTypes` → точное совпадение; после выбора `materializeCallArrayLiterals`). `Array<Elem,N>`
  без заполнителя — строго `N` элементов; заполнение только `... expr ...`/`...` (capacity=N, существующий ellipsis).
  Вложенные контейнеры рекурсивны. Вызовы из var init/assign/return/поля/аргументов — единый материализатор.
- **⚠ N3 (`Vector<T>[i]`):** `templateParamsNeedingDeduction(reg, sig, receiver)` исключает типовые параметры,
  фиксированные типом получателя (класс-шаблон/внешний generic-контекст); только оставшиеся требуют унификации.
  Используется в `method_call_typer` и `operator_resolve`; для free-операторов фильтр не применяется.
- **⚠ Диагностика перегрузок:** список кандидатов — единый `reportOverloadCandidates` (notes) для всех форм;
  DEF-4 fix-it односимвольного литерала — `attachCharLiteralAmbiguityFixits` (ambiguous `Char`/`StrChar`).

- **⚠ Statement-only в позиции значения (`x := { ... }`):** единая точка `TyperBase::rejectStatementInValuePosition`
  (kindCategory == StmtOnly) — диагностика до кодогена; применяется в `VarTyper` и `BinaryTyper`.
- **⚠ `_iif_`/`iif` (ленивый выбор значения):** 3 позиционных аргумента, условие — общий
  `semantic::checkConditionHasLogicalValue`, общий тип ветвей выбирается по `overloadConversionRank`;
  void-ветвь у функции без аннотации определяется по `CallExpr::resolvedSignature` (`returnType == INVALID`),
  т.к. в модели `INVALID == Void`; кодоген эмитит C++ `?:` (лениво, без вызова интринсика).

- **⚠ Границы native-шаблонов с functor-параметром:** пользовательский `Compare`/`Hash`/`KeyEq` (`operator()`, системное имя `_call_`) в любом типовом аргументе снимает bound-проверку ключа K (C++-семантика std::map/unordered_map); без функтора default-ключ проверяется fail-closed. `sizeof`/`alignof` — интринсики (результат UInt64, операнд-тип/выражение, layout делегирован C++).

- **⚠ `RefTyper`:** `&?` от sync `shared` наследует `accessPolicy`/`impl` в `weak`; `&` — единый
  address-of/borrow (`dependent`) для любого lvalue (включая `shared`-хендл), `&?` — weak только из
  `shared` (`kObserveWeak`); неявное `shared→weak` запрещено; `x :=: _` (move-discard) допустим в
  инициализаторе/присваивании `unique`; проверка `return` идёт тем же `checkAssignmentNarrowing`
  (через `ExprTyper::checkAssignmentType`).

## Relations

- `semantic/core` (обход/резолв), `types` (`resolveCall`/TypeData), `semantic/decl` (объявления),
  `semantic/ref` (ссылочные формы), `transpiler` (читает материализованные факты).
