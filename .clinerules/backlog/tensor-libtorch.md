# Backlog: тензор (built-in type `Tensor`) — полная реализация возможностей libtorch

## Контекст

`Tensor` — предобъявленный Core-тип языка; реализация — провайдер-модуль stdlib
(`include/stdlib/core/tensor.src`, модуль `tensor`; заголовок `include/stdlib/core/tensor.hpp`),
C ABI над libtorch — сменные backend-плагины. Текущее состояние:
- компилятор torch-агностичен; рантайм-коннектор **`tensor`** (loader `libtrust_tensor.so`) собирается и
  поставляется **всегда**, без флага `WITH_TORCH` (опция удалена); backend-плагины
  `libtrust_tensor_torch_<variant>.so` собираются по КАЖДОМУ объявленному варианту; libtorch —
  **рантайм-зависимость** плагина (loader предзагружает `DT_NEEDED` через `RTLD_GLOBAL`), при отсутствии —
  рантайм-ошибка загрузки плагина, а не ошибка сборки;
- capability-гейт `with-torch` снят (артефакт `tensor` capability не объявляет);
- арифметика `+ - * /` (⊗tensor, ⊗скаляр); сравнения `== != < <= > >=` и логические `&&`/`||`
  (поэлементный `Tensor<Bool>`); broadcasting статических форм — единственный владелец
  `types/tensor_broadcast.hpp`;
- индексация `t[i]`/`t[i,j]`, срез `t[a..b..step]`, расширенный индекс `...`/`:None` (`_`) — через единый
  `[]`-вход; методы `shape/rank/size/at/matmul/reshape/sum`;
- поэлементные `neg/abs/exp/log/sqrt`; редукции `max/min/mean` (0-dim, same dtype); трансформации
  `transpose/flatten/squeeze/unsqueeze`;
- sparse-тензоры `:SparseTensor[...]` (COO, `toSparse()`/`toDense()`);
- инициализация из строки/словаря (объявленные языковые конверсии) с выводом общего dtype/shape;
- вывод тензора целиком (`std::formatter<trust::Tensor<Elem>>`);
- выбор CPU/GPU и backend-плагина — в рантайме.

## Остаток

- **Вариант B (условно, только при критичности размера):** матрица dtype/session в C ABI и два «вкуса»
  коннектора (CPU-only / CPU+CUDA). Это упаковочная оптимизация: текущая архитектура (libtorch только в
  плагинах, тонкий torch-агностичный loader) уже даёт нужное разделение; отдельного кода не требует.
- **Одиночный `Range` внутри расширенного мульти-индекса тензора** (`t[a..b, i]`) — не поддержан, явная
  диагностика (базовый индекс `...`/`:None` и rank-1-срез `t[a..b..step]` работают).
- **`[[...]]`-comprehension** (послойный тензорный литерал с comprehension/раскрытием) — устаревший
  синтаксис NewLang, не реализуется; литерал задаётся вложенным словарём + `...`.

## Аналоговые возможности других библиотек (NumPy / PyTorch / JAX — ориентир, не согласовано)

Перечислено как устоявшийся стандарт зрелых тензорных библиотек; служит приоритизацией будущих работ.

- редукции по оси (`sum/mean/max/min/prod/std/var` с `axis`, `keepdim`); `argmax/argmin`,
  `count_nonzero`, `cumsum/cumprod`, `norm`;
- fancy/advanced indexing: индексация целочисленными массивами, булевы маски, `where`, `masked_select`;
- соединение/разбиение: `cat/concat/stack/split/chunk/pad/tile/repeat`;
- представления без копии: `view/permute/expand/narrow/broadcast_to/contiguous`;
- линейная алгебра: `dot/inverse/solve/det/eig/svd/qr/norm(p)`;
- фабрики/инициализаторы: `zeros/ones/eye/arange/randn/full/linspace`;
- приведение типов и промоушен dtype (`.to(dtype)`, смешанные операнды); `item/numel`;
- дополнительные поэлементные: `pow/sin/cos/round/floor/ceil/trunc/clamp/sigmoid/tanh/softmax`;
- sparse глубже: `nnz/coalesce`, индексация/срез sparse, другие форматы (CSR/CSC);
- выбор device в языке: `to(device)`, `cpu()/cuda()`.

## DoD (будущей задачи)

- `_build/trust-build.sh` без ошибок; `timeout 900 _build/trust-build.sh --target run_tests` — 100%.
- Каждая новая возможность — с тестом (lit codegen/e2e/diag); никаких silent fallback.
- docs ru/en + `MEMORY.md` затронутых зон — в том же change set.

