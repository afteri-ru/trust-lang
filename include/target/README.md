# target — контракт цели

Компонент владеет **целевыми C++-фактами**, которые не должны находиться в языковой модели
(`types`/`ast`): целевой платформенный контракт (`TargetInfo`: triple, стандарт C++, features,
провайдер сборки), **уровни целевого стандарта C++ (`cpp_standard.hpp`: `c++11`…`c++26`) и каталог
C++-конструкций с их минимальным стандартом (`cpp_features.hpp`)**, разбор triple (`ParsedTriple`,
`triple.hpp`; авторитет `llvm::Triple`, host — `llvm::sys::getDefaultTargetTriple`), C/C++-имя
нативной привязки и C++-суффикс сигнатуры объявления (`DeclCppFacts`), C++-имя типа/целевые
`#include`/библиотеки линковки/C++-имя нативного шаблона (`CppTypeFacts`), привязки нативных методов
(`MethodDelegates`) и таблица рантайм-символов (`runtime_symbols.hpp`). C++-рендеринг — в кодогене
(`transpiler/type`), порт чтения фактов — `TypeCppFactsView`. ([target.facts-owner]/[toolchain.outside-pipeline]; владелец строк §4 —
`ARCHITECTURE.md`, «Целевой контракт».)

- Владелец времени жизни — **per-run** `TargetContract` (создаёт `Pipeline`).
- Порт доступа для потребителей — `Context::target()` (невладеющая ссылка, как `Context::types()`).
- Компонент **не зависит** от `types`/`ast`: целевые факты живут здесь, языковая модель к ним не
  обращается ([fact.delegated]/[component.acyclic-graph]/[target.facts-owner]). Языковая модель хранит только `target`-нейтральные факты/предикаты.
