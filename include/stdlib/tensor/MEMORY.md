# MEMORY.md

> scope: include/stdlib/tensor
> role: persistent-memory
> last_reviewed: 2026-11-22
> review_period: 30

## Architecture

Провайдер-пакет `tensor.trust` (toolchain resource): реализация предобъявленного Core-типа `Tensor`
(привязки методов к членам `trust::Tensor`) + контракт линковки с toolchain-плагином `tensor_cpu`.
Публичный заголовок `stdlib/tensor.hpp` (`trust::Tensor<Elem>`, `TensorHandle`) — self-contained, БЕЗ
torch-заголовков; C ABI — `stdlib/tensor_backend.hpp`; оба доставляются САМИМ пакетом, не `stdlib.trust`.

## Facts and invariants

- `@[link("tensor")]` — логическое имя; артефакт превращает его в `-ltensor_cpu`.
- Без `WITH_TORCH` (`TRUST_HAS_TORCH` не определён) использование пакета даёт диагностику «requires
  capability 'with-torch'» ДО линковки; это не linker error.
- Приложение линкует только плагин `tensor_cpu`; libtorch — транзитивная зависимость плагина и в публичный
  интерфейс не попадает.
- `Tensor` — предобъявленный тип: без провайдера кодогенерация даёт «implementation of built-in type
  'Tensor' is not defined; load provider 'tensor'».
- Сырой libtorch API в этот пакет не входит (для него нужен отдельный opt-in `torch` provider).

## Decisions

- Тяжёлые/ABI-нестабильные библиотеки (libtorch) не пакуются в `.trust`; пакет объявляет toolchain-артефакт,
  а реализация инкапсулируется в плагине.

## Relations

- Модель артефактов — `package/MEMORY.md`; резолвер — `pipeline/MEMORY.md`;
  self-contained заголовок — `runtime/MEMORY.md`; предобъявление — `types/MEMORY.md`.
