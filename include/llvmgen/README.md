# llvmgen - LLVM backend

## Назначение

Нативный бэкенд кодогенерации: понижение HIR в LLVM IR (`llvm::IRBuilder`) и эмиссия
объектного файла через `llvm::TargetMachine`. Манглинг имён C++-рантайма выполняется через
Clang (`clang::ASTContext::createMangleContext`), поэтому Clang — первоклассная зависимость
фасада. Стадия конвейера (`Llvm` в `BACKEND_STAGE_LIST`) реализована в плагине `libtrust-llvm.so`
(`BackendAbi::stages`, [backend.boundary-by-tool]) и вызывает фасад `trust::llvmgen`; host лишь связывает стадию с плагином.

## Архитектура

- **Публичный API** — `llvmgen/llvmgen.hpp` (фасад): `emitIr` (HIR → текстовый LLVM IR),
  `emitObject` (IR → объектный файл), `mangleFunction` (манглинг через Clang);
  `llvmgen/diag.hpp` — диагностики владельца (`Unsupported`, `Codegen`).
- **Реализация — runtime-плагин `libtrust-llvm.so`** (компонент header-only): его TU
  (`impl/codegen.cpp`, `impl/llvm_bridge.cpp`, `impl/object_emit.cpp`, `impl/mangle_service.cpp`)
  собираются в разделяемую библиотеку (LLVM + Clang) и экспортируют `trust_backend_llvm()`; строка
  стадии `Llvm` (`stages.hpp`) — диспетчер. Собирается только при
  `TRUST_BUILD_LLVM_BACKEND`.
- Поддерживается скалярное подмножество: entry-функция, `@print` со строковым литералом,
  `return`; неподдерживаемое (встраиваемый C++, ручные атрибуты, прочие типы/узлы) —
  fail-closed диагностика `Unsupported`.

## См. также

- `MEMORY.md` — интерфейс и инварианты; `pipeline/backend/MEMORY.md` — стадия `Llvm`.
