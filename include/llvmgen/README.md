# llvmgen - LLVM backend

## Назначение

Нативный бэкенд кодогенерации: понижение HIR в LLVM IR (`llvm::IRBuilder`) и эмиссия
объектного файла через `llvm::TargetMachine`. Манглинг имён C++-рантайма выполняется через
Clang (`clang::ASTContext::createMangleContext`), поэтому Clang — первоклассная зависимость
фасада. Стадия конвейера (`Llvm` в `BACKEND_STAGE_LIST`) живёт в `pipeline/backend` и
вызывает фасад `trust::llvmgen`; сам компонент от `pipeline` не зависит.

## Архитектура

- **Публичный API** — `llvmgen/llvmgen.hpp` (фасад): `emitIr` (HIR → текстовый LLVM IR),
  `emitObject` (IR → объектный файл), `mangleFunction` (манглинг через Clang);
  `llvmgen/diag.hpp` — диагностики владельца (`Unsupported`, `Codegen`).
- **Две цели:** статический `llvmgen_lib` (HIR-понижение, диагностики) и SHARED
  `trust_llvm` → `libtrust-llvm.so` (LLVM + Clang: `impl/llvm_bridge.cpp`,
  `impl/object_emit.cpp`, `impl/mangle_service.cpp`). Общая граница — std-only `impl/llvm_bridge.hpp`.
- Поддерживается скалярное подмножество: entry-функция, `@print` со строковым литералом,
  `return`; неподдерживаемое (встраиваемый C++, ручные атрибуты, прочие типы/узлы) —
  fail-closed диагностика `Unsupported`.

## См. также

- `MEMORY.md` — интерфейс и инварианты; `pipeline/backend/MEMORY.md` — стадия `Llvm`.
