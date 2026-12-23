# MEMORY.md

> scope: include/ast (public API)
> role: persistent-memory
> last_reviewed: 2026-12-22
> review_period: 30

## Architecture

Поток: Lexer → Term → Macro/Parser → `TermToAstConverter` → AST. `AstNodeBase` — kind + `MapperRange`;
Term не хранится, текст — mixin `WithText`. **Две таблицы AST (ключи не совпадают):** `PARSER_TOKEN_KINDS(T)` —
ключ `kind` (kind→класс+категория кодогена); `AST_SLOT_CLASSES` (`slots/node_slots_x.hpp`) — ключ `class`
(состав/владение/обход). Публичный путь определения классов — `ast_nodes.hpp`.

Детали подкаталогов — в их `MEMORY.md` (`nodes/`, `slots/`, `convert/`).

## Facts and invariants

- **⚠ Имя объявления — единый аксессор `ast/decl_name.hpp` (`declaredNameOf`/`isDeclarationNodeKind`):** `TypeDecl` — Binary-обёртка (`Name ::= ...`), trust-имя лежит в `m_left` (не traversed-ребро); второй разбор имени объявления по kind/тексту запрещён ([fact.owner]). Потребитель — макро-изоляция `transpiler`.
- **⚠ Аргументные факты вызова — единое хранилище `CallResolution` (`ast/call_resolution.hpp`):** `boundArguments`/`argumentCasts`/`templateArguments`/`isExplicitTemplateArgsRequired`/`isNativeOverloadResolved` на узлах вызова (`CallExpr`/`Binary`/`DictLiteralNode`/`RefTakeExpr`/`RefMakeExpr`; `RuntimeDispatchAlternative::resolution`); поля приватны, потребители читают только аксессоры, второй записи на узле нет ([fact.owner]/[call.single-entity-and-axes]).
- **⚠ Проекция type-state значения — `ast/value_state.hpp` (ЕДИНСТВЕННОЕ определение «kind узла → поле»):**
  владелец факта (и единственный писатель слотов) — `semantic`; и семантика (`ExprFacts::exprState`), и
  кодоген читают тип значения только через `ast::materializedValueType`; вторую таблицу не заводить.
- **⚠ Проекция «значение аргумента / параметр по ПОЗИЦИИ» — `ast/value_slots.hpp` (`argumentValueAt`,
  `argumentCount`, `hasNamedArguments`, `parameterAt`, `templateBindersOf`):** единое разворачивание `boundArguments`→`m_args`/`CallArgument` и `FuncDecl::m_params`.
  `templateBindersOf` — ЕДИНЫЙ владелец соответствия «позиция явного шаблонного аргумента → биндер» (не-`TemplateParam` узлы пропускаются) для семантики и кодогена.
  Потребители (`optimize`, кодоген) не разворачивают слоты сами ([fact.owner]/[layer.owner-transfer]). **⚠ Факты вызова — единый типизированный доступ `ast::callSiteOf(node)`** (`CallSiteView`, `value_slots.hpp`): фасад над `CallExpr`/`Binary`/`RefTakeExpr`/`DictLiteralNode` (аксессоры `callee()`/`effectiveSignature()`/`axes()`/`methodOwner()`/`boundArguments()`/… + `runtimeDispatch()`, у носителя без плана — неактивный); фасад фактов не хранит, данные принадлежат узлу; читатели (кодоген/верификатор/llvmgen) для этих носителей обращаются только через него (не-вызов `RefMakeExpr` и value-запись альтернативы плана в фасад не входят), писатель — семантика (писательский API). **⚠ `$N` — синтаксический `ArgRefExpr`:**
  все `$N` (включая `$0`) лексятся одним `ARGUMENT`; `TermToAst` строит `ArgRefExpr` с `argIndex`; роль
  (`$0` → приёмник метода и т.п.) определяет СЕМАНТИКА (`NameResolutionPass`), а не лексер/парсер.
  Семантический `SelfExpr` (лист, `resultType`, кодоген эмитит `(*this)`) синтезируется только после
  разрешения роли; `CallArgument` без `m_value` значением-приёмником НЕ является.
- **⚠ Предикат «объявление задаёт сущность» — `ast/definitions.hpp` (`definesEntity`):** единственное
  определение факта; `module_loader`/`pipeline` его не пересобирают. Тела record/class — `isRecordTypeDecl`.
- **⚠ Два обхода дерева:** `children()` — только `Traversed`; `m_trust`/контракты/инварианты — `Internal`.
  Потребителю полного owned-состава — `ast/owned_walk.hpp`; собственные списки исключений запрещены.
- **⚠ Конверсия Term→AST не зависит от `session` ([component.acyclic-graph]):** порт `ConvertServices{diag, attrs, opts, strings}`
  (`ast/convert_services.hpp`) собирает владелец (`makeConvertServices`).
- **⚠ Инвариант kind→класс ОБЯЗАТЕЛЕН:** узел с `Kind` обязан быть классом из `PARSER_TOKEN_KINDS`
  (иначе `is<T>()`/`as<T>()` — UB: класс выводится из kind, RTTI нет). kind↔класс НЕ 1:1: разные kinds —
  одинаковый класс при той же структуре (задаётся вторым полем); новый класс, повторяющий структуру
  существующего, запрещён; перечень классов производится из `AST_SLOT_CLASSES` + `static_assert`.
- **⚠ default-конструктор любого узла даёт `kind = END`:** узел-замена обязан задавать kind явно.
- **⚠ Запись kind — ОДИН путь:** инициализация/уточнение — только `setKind` (проверка `sameNodeClass`);
  прямой `m_kind =` вне базы запрещён. Ручные конструкторы объявлений задают kind в базе
  (`Decl(ParserToken::Kind, name)`), а не переклассификацией после `IdentName` (смена класса — `EXPECT`).
  Листовые узлы без собственной инициализации наследуют терм/manual-конструкторы (`using Base::Base`).
- **⚠ Типы в AST: state — `QualType`, identity — `TypeId`.** Где state (const/inferred) обязан доехать до
  кодогена, поле хранит `QualType`; `TypeId` — для identity/ключей. Потеря state — дефект.
- **⚠ Идентичность объявления ([identity.declaration-determinism]) — `Decl::declId()` (`location/decl_id.hpp`):** назначается
  `assignDeclarationIds` (pre-order) в порядке объявлений модуля, переживает клонирование;
  синтетика id не несёт. `NodeId` (id на каждый узел) не вводится; адрес узла идентичностью не является.
  **⚠ Назначение ИДЕМПОТЕНТНО по РЕЗУЛЬТАТУ:** повторный вызов на дереве, уже несущем id модуля (по
  `ownerHash`), — no-op. **Вызывать можно только ДО семантики:** после неё в AST вставлены синтетические
  объявления (напр. временная `match` `_matchN`), и переприсваивание сдвинуло бы ординалы, разойдясь с
  `DeclCppFacts` (экспортные C++-имена по `DeclId`) — молчаливая потеря/дублирование объявлений модуля.
- **⚠ Сайт импорта в AST — `ModulePart{index, body, projection}`:** всё видимое с сайта — ОДИН объект
  `SiteProjection` (отфильтрованный экспорт, namespace-алиасы, несовпавшие маски, protected-флаги);
  владелец проекции — кэш загрузчика (`shared_ptr`), правило видимости — `types/names.hpp`.
- **⚠ Слои представления:** `Term` — разбор, `AstNode` — AST, `HirModule` — производная (клон+lowering).
  AST после `run()` неизменяема; кодоген/flow — HIR. Детали узлов — `nodes/MEMORY.md`, конверсии —
  `convert/MEMORY.md`, слотов — `slots/MEMORY.md`.
- **⚠ ref-вид: единая точка разбора — `ast/ref_syntax.hpp`** (`refKindFromAttrArgs`, `refKindOfAttr`,
  `refKindOfTypeNode`, `refKindOfTypeSpec`). НЕ дублировать разбор по месту.
- **Типизированный доступ без RTTI:** `is<T>()`/`as<T>()` через kind→класс; `as<T>()` при неверном kind —
  FAULT. `dynamic_cast`/`static_pointer_cast` по AST ЗАПРЕЩЕНЫ. Контракты объявления — `trustContracts()`.
- **⚠ `visit_<Kind>`** у потребителей — осознанная compile-time проверка полноты, НЕ дублирование; no-op в
  default-базу выносить нельзя.
- **⚠ Предикаты множеств kind — `ast/token_base.hpp`:** потребитель kinds повторно не перечисляет.
- **⚠ ОБРАЗЕЦ (`~~`/`~~~` с dict-списком справа) — РОЛЬ УЗЛА, а не значения:** `DictLiteralNode::isRequirement`
  ставит name resolution; пока факт стоит, узел НЕ отдаёт value-детей; `requirementType` — решённый `TypeId`
  требования (кодоген строит constraint без повторного интернирования).
- **⚠ Классификация DictLiteral как ОБЪЯВЛЕНИЯ `:Enum`/`:Variant` — `enum_variant_decl.hpp` (`enumVariantDeclKindOf`):**
  постфикс `(...):Enum/:Variant` — объявление, префикс `:Enum(...)` — type-call (значение). ЕДИНЫЙ предикат
  `semantic`/`transpiler`; повторное сравнение текста аннотации запрещено ([fact.single-derivation]).

## Relations

- `attrs` (раскладка `AttrId`, unhandled/unknown), `ir` (клон+lowering, HIR), `types` (identity/state),
  `location` (`MapperRange`, `DeclId`), `transpiler`/`semantic` (потребители).
