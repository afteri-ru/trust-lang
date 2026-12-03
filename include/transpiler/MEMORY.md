# MEMORY.md

> scope: include/transpiler (public API)
> role: persistent-memory
> last_reviewed: 2026-12-05
> review_period: 30

## Architecture

`CppTranspiler` — единственный публичный API (`transpiler/transpiler.hpp`, флаги — `transpiler/emit/diag.hpp`):
фасад-драйвер (`driver/`), HIR-вход, данные анализа — только из полей узлов. Транспилятор — ТОЛЬКО
кодогенерация (анализ структуры зашит lowering'ом). Конструируется из порта `CodegenServices` (псевдоним
единого порта прогона `RunServices`, `session/run_services.hpp`), собираемого `Pipeline`; поэтому
`session_lib` — PUBLIC-зависимость.

| internal-подкаталог | ответственность |
|---|---|
| `transpiler/emit/` | `CppEmitContext` и эмиттеры Decl/Stmt/Expr/Contract; все детали эмиссии — там |
| `transpiler/type/` | `TypeNameResolver`/`TypeIncludeCollector`: C++-имя, include/link/POD |
| `transpiler/module/` | модульные юниты: заголовок модуля, out-of-line, umbrella-фасад |

## Facts and invariants

- **⚠ `:Variant`-значение:** тип эмитится `struct V : trust::Variant<V, Alts...> { using Base=...; using Variant=Base::Storage; [константы-члены]; count(); kMemberNames; }`; bare-альтернатива → `trust::None` (языковой unit `:None`, НЕ `std::monostate`). Конструктор альтернативы — `V::make<I>(args)`; извлечение — `std::get<I>((v).value)`; `~` — `(v).value.index()==I` (NominalRuntimeMode::kVariantMemberIndex); печать — helper по `kMemberNames[value.index()]` (prologue/formatter как у enum).
- **⚠ Вход — HIR** (клон AST + lowering): исходная AST не читается/не мутируется; `SemicolonStmt`, метки/goto,
  временные материализованы; MIR не подаётся. Данные анализа — только из полей узлов; `SymbolTable` не
  передаётся.
- **⚠ Одна единица — один транспилятор:** транзиентные факты эмиссии не переживают второй `generate*`;
  повторный вызов — ICE (E6/R1).
- **Term-изоляция:** транспилятор не обращается к Term — только `MapperRange`/текст узлов-носителей.
- **⚠ Runtime-дескрипторы — по фактам семантики, а не по виду оператора:** `runtimeMetadataNeedOf`
  над `TypeCheckPlan` и `Binary::m_castTarget` (рантайм-каст `~>`/`~>?`); повторного решения по
  `m_op`/`Group` в кодогене нет.
- **Класс эмитит ЕДИНЫЙ `DeclEmitter::emitCppClass(CppClassSpec)`:** record, обёртка нативного типа и
  генерируемый builtin-класс лишь собирают спеку. Члены — в порядке объявления; доступ — по
  `AstNodeBase::visibility`.
- **⚠ Объявление user-оператора — реализация + делегатор:** тело оператора эмитится как ИМЕНОВАННАЯ
  реализация под СВОИМ системным именем (dunder `_add_`); `target::cppOperatorImplName` — identity
  (единственный владелец), через `CppEmitContext::operatorImplName`. Свободная реализация изолируется
  `namespace trust` (dunder вне глобальной области), member — в области класса. C++ `operator…`
  (если оператор существует в C++) — тонкий ДЕЛЕГАТОР, вызывающий реализацию (`emitOperatorDelegator`:
  free → `trust::_add_(...)`, member → `this->_add_(...)`); операторы без C++-аналога
  (`//`,`//=`,`===`,`!==`; `target::cppOperatorHasCppForm=false`) делегатора не имеют — только реализация.
  Контракты/инъекции живут в РЕАЛИЗАЦИИ (единственный источник вычисления, R1). Диспетчер выражения зовёт
  `CppEmitContext::operatorCppName` (operator… при C++-форме, иначе `trust::<dunder>`).
- **⚠ C++-имя нативной привязки кодоген НЕ хранит:** читается у `target::DeclCppFacts` по `DeclId`;
  предикат `@[matcher]` резолвит семантика, кодоген по тексту не резолвит (R53).
- **⚠ Динамический каст `~>` (`ExprEmitter::emitCastOp`):** читает ТОЛЬКО `Binary::m_castTarget`/`m_castStatic`
  (семантика — владелец). `m_castStatic` → `static_cast<T>` (элизия); иначе `:Any` →
  `trust::anyTypeMatches<T>(v, tid)` + `v.getAs<T>()`, провал → `trust::OutcomeMinus`; для `~>?` (CastSafe)
  результат — `std::optional<T>` (провал → пусто). Целевой C++-тип —
  `m_names.emitTypeNameForNode(n.m_right)`; `tid` — `runtimeTypeIdLiteral(...)`. Своего решения «static/dynamic»
  кодоген НЕ принимает (R1/R2).
- **⚠ C++-класс контейнера — по ВИДУ типа, НЕ по константности:** `TypeNameResolver::renderArray` печатает
  `std::vector<Elem>` для `:Vector` и `std::array<Elem, N>` для `:Array` (N обязателен, иначе диагностика).
  Второго решения «vector/array» в кодогене нет (R1/R37); инклуды `<vector>`/`<array>` — on-use.
- **Наборы типов как ЗНАЧЕНИЕ** кодоген не эмитит — явная ошибка; копий семантических фактов нет
  (форма/тип/имя — через аксессоры `types`, R1/R14).

## Decisions

- **Временные переменные создаёт ТОЛЬКО анализатор (lowering)** — реальные узлы AST с уникальным именем и
  выведенным типом; исключения: entry в однофайловом режиме, `x :=: _`, постфиксный `x++`/`x--`.
- **Init-условия:** `m_init` эмитится отдельным C++-блоком с вложенным оператором; кодоген временных не
  создаёт, `$^` в init/условии запрещён семантикой.
- **Кодоген НЕ зависит от анализатора:** общие продукты — `include/analysis`; режимы — данными.

## Relations

- `ast`, `types`, `analysis`, `target` (целевые факты), `session` (порт прогона), `pipeline`; детали —
  `emit/MEMORY.md`, `type/MEMORY.md`, `module/MEMORY.md`.
