# Backlog: тензор (встроенный тип `Tensor`) — полная реализация возможностей libtorch

> status: backlog — будущая задача

## Цель

Встроенный тип `Tensor` обеспечивает возможности зрелой тензорной библиотеки (libtorch): поэлементная арифметика/сравнения/логика с broadcasting, индексация/срезы/расширенные индексы, редукции, трансформации формы, sparse-представление, инициализация из строки/словаря, вывод значения, выбор устройства (CPU/GPU). Конкретная вычислительная библиотека скрыта за сменным провайдером; компилятор от неё не зависит.

## Остаток

- Упаковочная оптимизация размера (разделение конфигураций по варианту/сеансу) — только при критичности размера.
- Одиночный диапазон внутри расширенного мульти-индекса тензора.

## Ориентир (возможности зрелых тензорных библиотек)

- редукции по оси (sum/mean/max/min/prod/std/var с осью и keepdim); argmax/argmin, count_nonzero, cumsum/cumprod, norm;
- fancy/advanced indexing: целочисленные массивы, булевы маски, where, masked_select;
- соединение/разбиение: cat/concat/stack/split/chunk/pad/tile/repeat;
- представления без копии: view/permute/expand/narrow/broadcast_to/contiguous;
- линейная алгебра: dot/inverse/solve/det/eig/svd/qr/norm(p);
- фабрики/инициализаторы: zeros/ones/eye/arange/randn/full/linspace;
- приведение и промоушен dtype (to(dtype), смешанные операнды); item/numel;
- дополнительные поэлементные: pow/sin/cos/round/floor/ceil/trunc/clamp/sigmoid/tanh/softmax;
- sparse глубже: nnz/coalesce, индексация/срез sparse, другие форматы (CSR/CSC);
- выбор устройства в языке: to(device), cpu()/cuda().
