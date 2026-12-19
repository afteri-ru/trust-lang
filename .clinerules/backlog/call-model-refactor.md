# Backlog: полный рефакторинг call-model

> status: completed — этапы 1–10 и этап 11 (A–E) завершены: единый дескриптор builtin и поиск по идентичности, единый маппинг Failure→диагностика, единый сборщик member∪extension / финишер, владелец static/qualified вызова только из name resolution; финальный прогон build + run_tests зелёный

## Цель

Привести модель вызова и её реализацию к единой практике промышленных компиляторов без переходных
состояний и особых веток: одна сущность вызываемого объявления, один неизменяемый результат
разрешения вызова, один конвейер выбора перегрузки и один путь чтения фактов кодогеном.

## Принципы (DoD каждого этапа)

- Этап независимо проверяем: `clang-format` → `_build/trust-build.sh` (0 ошибок) →
  `timeout 900 _build/trust-build.sh --target run_tests` (зелёные).
- Этапы с намеренным разрывом консистентности (второй владелец факта, массовая миграция тестов) —
  только через `TRUST_REFACTOR_SKIP_TESTS` (AGENTS §10.1); на конечном этапе `OFF` и всё зелёное.
- Признак завершения этапа — «тест удаления»: `grep` по удалённым/временным именам пуст; у каждого
  факта один аксессор владельца (R1/R2). Машинных гейтов-метрик нет (AGENTS §15).

## Этапы (порядок выполнения)

### Этап 1. Tensor-методы: 17 шейп-зависимых → обычные `Methods`

Сейчас 17 методов (`sum/matmul/reshape/abs/exp/log/sqrt/neg/max/min/mean/transpose/flatten/squeeze/
unsqueeze/toSparse/toDense`) разрешаются отдельной ранней веткой `AccessResolver::resolveTensorMethodCall`
мимо `MethodTable` (синтетические `CallableOverload` — только для identity/имени; список имён — из
X-macro каталога, диспетчеризация — `switch` по `TensorMethodId`). `rank/size/shape/at/_getitem_` уже
идут обычным методным путём (`.src` + `MethodTable`).
- Перенести шейп-зависимые методы на обычный method-путь (объявление в `.src`/`MethodTable` либо единый
  провайдер методов тензора), убрав спец-ветку и строковую диспетчеризацию.
- DoD: 17 методов идут единым method-call путём; «тест удаления» по `resolveTensorMethodCall` (если
  убрана) и строковым веткам; тесты на все 17 методов (`CallSelection`, `methodOwner`,
  `effectiveSignature`).
- Риск: сигнатура зависит от статической формы (`signatureDependent`) — механизм вычисления
  `effectiveSignature` из формы должен сохраниться.

### Этап 2. Единая запись `Callable` (строгий sum-type)

Заменить `CallableRegistry::Record` (два `std::optional`) на строгий sum-type (`DeclaredCallable` /
`BuiltinCallable` / compiler-operation), payload-вариант для встроенных операций, без дефолтных
payload-полей «чужого» вида и без ручного `sameOperation`; аудит владения свойствами объявления
(`access`/`isVirtual`/`isFinal`/`isConst`/`nativeCpp`/`forwardDeclared`/`binders`/`namespacePath`) по
§4/R49 — один владелец и одна зона записи.
- DoD: невалидные состояния (`оба пусты`/`оба заполнены`) невозможны тип-системой; `Record` удалён;
  «тест удаления» по полям-дублям; unit-тесты на невозможность невалидных состояний.

### Этап 3. Единый `CallResolution` на узле вызова

Неизменяемый результат (один писатель + аксессоры) с `target`-вариантом (`Declared`/`Indirect`/конструкция),
всегда валидной `effectiveSignature`, `ImplicitObject`, `boundArgs`, `argCasts`, `templateArgs`; удалить
разрозненные поля `CallExpr::boundArgs/argCasts/resolvedTemplateArgs/explicitTemplateArgsRequired/
resolvedNativeOverload/aggregateInit`, `DictLiteralNode::aggregateInit`.
- DoD: поля-дубли удалены (grep пуст); один аксессор; `verifyTypedAst` проверяет инварианты
  `CallResolution`; тесты выбора вызова.
- Риск: `boundArgs` невладеюще ссылается на узлы (`format`-строка → узел callee) — учесть ремап при
  клонировании HIR.

### Этап 4. Единый `CallResolver`

Абстракция провайдера кандидатов, один билдер `OverloadCandidate`, bind named/default как стадия, один
маппинг `OverloadResolution::Failure → диагностика`, одно формирование `CallResolution`; удалить
дублирующиеся `resolveCallOverload`/`resolveCallOverloadWithTemplates`/`resolveCallablePositional`/
`resolveFreeCallBound/Positional`/`reportBound*`/`reportPositionalFailure`.
- DoD: один конвейер разрешения; «тест удаления» по старым входам; тесты диагностик неоднозначности.

### Этап 5. Единая модель `ImplicitObject`

Неявный объект — отдельный компонент ранжирования для всех member-форм (method/member-only/операторы/
`()`/`[]`/конверсии/расширения); убрать `memberOnly`, `objectOwner`+`arguments[0]`-получателя,
`callParameterBase`/`receiverInArgs`/`argOffset` и обход ранжирования abstract-builtin owner.
- DoD: единый `ImplicitObject`; поля-обходы удалены; тесты member-форм.
### Этап 6. Формы вызова: ортогональные оси вместо `CallForm`

Разделить вид callee (function/method/operator/constructor/conversion/call-operator/variant-ctor/
intrinsic/runtime-symbol), синтаксическую форму (direct/dot/explicit-instance/qualified-static/
explicit-template) и вид конструкции (ctor/aggregate-positional/aggregate-designated/variant-alternative);
общий `CallSite`-доступ для `CallExpr`/`Binary`/`RefTakeExpr`/`DictLiteralNode`.
- DoD: `CallForm` разложен на оси; потребители читают нужную ось; матрица форм покрыта тестами.
- Риск: много потребителей `CallForm` — вести через изоляцию тестов (§10.1).

### Этап 7. Кодоген и верификатор — только чтение

Убрать fallback-деривацию `methodOwner`/области default-аксессора, текстовое переразрешение callee
(`materializeQualifiedCallee`), выбор dunder/нативности по `requiredText`; единая проекция имени по
`DeclId` и `Callable`.
- DoD: в кодогене/верификаторе нет переразрешения по тексту; «тест удаления» по перечисленным именам;
  `--emit-cpp` lit-матрица зелёная.

### Этап 8. Оставшиеся builtin-сущности → единая модель объявлений

Перенести `intrinsic` и `runtime-symbol` в единую модель объявлений/операций (как обычные/синтетические
declarations с `BuiltinOrigin`), согласовав с типами и сериализацией; синхронизировать `ARCHITECTURE.md`
§3.J/§4, root `MEMORY.md`, `MEMORY.md` компонентов, `docs/content/ru` и `en`.
- Классификация обязательна: переносить только семантически вызовные сущности; компиляторные конструкции
  (`_iif_`, `_sizeof_`, `_alignof_`, стек-чеки) остаются отдельными операциями/узлами.
- DoD: единый вид объявления с `BuiltinOrigin`; параллельных таблиц нет.

### Этап 9. Правило лексического поиска в теле типа

Принять C++-образное правило (член скрывает внешнее имя) и убрать отдельный `markImplicitMember`;
либо явно зафиксировать целевое правило в `R65`/документации.
- DoD: правило зафиксировано в `R65` и документации; `markImplicitMember` удалён (при выборе C++-правила);
  тесты лексического поиска.

### Этап 10. Тесты полного рефакторинга

Матрица форм вызова (`--emit-cpp` + `%FileCheck`, compile-only, тяжёлая фаза), «тест удаления» ключевых
владельцев, тесты диагностик неоднозначности, тесты невозможности невалидных состояний (тип-система).

## Решения и открытые вопросы

- **Формат-цели НЕ сводятся в один callee (решение).** `std::format` (C++20 `<format>`, `{}`-грамматика,
  `kPrintFormatArgs`), `trust::formatPrintf` (printf-грамматика, C++17-совместимый рантайм, `kPassthrough`),
  `trust::formatDynamic` (runtime-строка, C++20, `kPrintFormatArgs`) различаются грамматикой, рантаймом,
  требуемым C++-стандартом и понижением аргументов. Единая модель — на уровне `Callable`/`CallSelection`/
  `ArgumentLowering` (формат-строка — обычный аргумент 0 договорных примитивов `format(fmt, args...)`);
  `format` — уже обычный вызов. Опциональная гигиена (не входит в обязательные этапы): единая таблица
  `style → {callee, checker, lowering}` для трёх фронтенд-входов; цели остаются разными.
- **member vs free-extension — РЕШЕНО (R65, Вариант A):** `x.f(y)` — единый набор кандидатов
  (члены ∪ видимые свободные расширения), строгое предпочтение уровня member > extension
  (`OverloadPreference`): применимый член побеждает, при отсутствии применимого члена выбирается
  расширение. Диагностики сохранены: `MethodShadowsFreeExtension` при выборе члена и применимом
  расширении — Warning по умолчанию (повышаемо `-Wmethod-shadows-free-extension=error`);
  `ExtensionShadowedByMember` — Warning.
- **intrinsic/runtime-symbol → declarations — с классификацией** (см. Этап 8): не все интринсики —
  обычные вызовы.


### Этап 11. Модель вызова без fallback (промышленная модель)

Цель: убрать обходные пути и недозаполненные результаты, приблизив модель к Clang/Rust/Go/Roslyn:
единый неизменяемый результат разрешения вызова, builtin/runtime-символы как полноценные объявления
в поиске имени, единый сборщик кандидатов/binding, один финализатор фактов, строгая fail-closed
проверка инвариантов и отсутствие текстовой идентичности.

- **A. Результат и контракты.** Закрытый результат разрешения (callable/builtin/indirect/constructor/
  aggregate), обязательная `effectiveSignature` для callable-целей, явный вид «без сигнатуры» только
  для компиляторных операций; fail-closed `CallableRegistry`; корректные метаданные
  `kTrustPrint`/`kTrustPrintErr` и материализованная сигнатура; усиленный `verifyTypedAst`.
- **B. Единый `CallSite` и finisher.** `makeCallSite` (включая `charSites` в named/default-ветках) и
  единый `finishCall` для всех форм; удалить предварительные записи `selection` и ручные финализаторы
  конструкторов/extension/ellipsis.
- **C. Кандидаты и binding.** Единый сборщик member ∪ extension (method/extension/closed-dispatch),
  один предикат `templateAware`, унификация операторных AST/type-путей и member-only `[]`/`()`.
- **D. Удаление fallback-идентичности.** Типизированное отношение объявленной конверсии вместо
  разбора `printer().typeNameOf`; владелец статического/квалифицированного вызова только из
  name resolution; tensor-сигнатуры по нормализованным аргументам; одиночная нативная функция через
  общий конвейер (явная политика делегирования преобразований вместо отсутствия сигнатуры).
- **E. Диагностика и синхронизация.** Один маппинг `Failure → ErrorId`; синхронизация
  `ARCHITECTURE.md`/`MEMORY.md`; тесты удаления и полный прогон (build + run_tests, lit full).

DoD этапа: все тесты зелёные, `grep` по удалённым fallback-именам пуст, `verifyTypedAst` не
пропускает отсутствие сигнатуры/callee для выбранного callable-таргета.

Выполнено в этапе 11 (промежуточно):
- `CallableRegistry::get` без static-fallback; `argumentLoweringOf` fail-closed для валидного
  незарегистрированного `DeclId` (kDeclared только для формы без callable).
- `makeCallSite` (charSites в named/default) + `applyResolvedConstructor` пишет единые
  `CallResolution`-факты; `callableCandidateIsTemplateAware` — единый предикат.
- `_print_`/`_eprint_`: `kPrintFormatArgs` + материализованная `(Auto,...Auto)->Void`.
- Одиночная native free-функция проходит общий финишер (`CallSelection`/`effectiveSignature`),
  C++-делегирование преобразований аргументов сохранено как свойство целевого контракта.
- Типизированный поиск объявленной конверсии (`TypeStore::nameOf`) вместо разбора печати;
  tensor-сигнатуры получают нормализованные `CallArgSite`-узлы.
- `verifyTypedAst`: строгий инвариант registered callee + effectiveSignature для разрешённого
  callable-таргета (с явными исключениями aggregate/indirect/intrinsic/runtimeDispatch/error-call).

Закрыто в этапе 11:
- builtin/intrinsic/runtime-имена в обычном symbol lookup: name resolution материализует
  `IdentName::resolvedBuiltin` по единому дескриптору `BuiltinCallableDescriptor`
  (`analysis/builtin_catalog.hpp`: операция-sum-type + проекции вида/имени/сигнатуры/lowering/checker);
  типер/верификатор/`function_attrs`/`typer_base` читают категорию/сигнатуру по `DeclId`.
- Полный builtin-дескриптор сигнатур/checker-хуков: `builtinSignatureOf` (печать/printf/dynamic-format),
  проверочный хук выбирается по `BuiltinCheckerKind` (`kPrintFormat`/`kIntrinsicAssert`).
- Общий сборщик member ∪ extension — `memberUnionExtensionCandidates` (method-call и closed-dispatch);
  единый финишер `CallTyper::finishCall`/`finalizeResolvedCall`.
- `reportCallFailureImpl` — один switch `Failure → ErrorId` (operator-форма различается ключом строки);
  `reportCallFailure` принимает только записи кандидатов.
- Владелец static/qualified вызова — из name resolution (`IdentName::resolvedStaticOwner` для
  `Type::member`, статическая и явная instance-форма).

DoD этапа достигнут: тесты зелёные, `verifyTypedAst` не пропускает отсутствие сигнатуры/callee для
выбранного callable-таргета, «тест удаления» по удалённым именам пуст.
