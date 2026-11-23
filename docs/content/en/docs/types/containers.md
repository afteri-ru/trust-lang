---
title: Ranges, arrays and tensors
weight: 11
tags: [types, collections]
---

Ranges, arrays and (in perspective) tensors are container (collection) types for working with
sequences and multidimensional data.

## Ranges (:Range)

A range is a type, an approximate analog of a "generator" in Python: it alternately yields elements in a given
interval with a given step. In the text, a range is specified by two or three elements separated by two dots:
`1..5` — from one to five (EXCLUDING 5: half-open `[1, 5)`) with the default step 1; the step is specified by the third element: `0..10..2`.
Ranges are **half-open**: `a..b` includes `a` and excludes `b` (like Python `range` and slices; the slice `a[i..j]` has the same semantics).
As the boundaries and the step, arbitrary **expressions** can be used (not only literals/variables):
`-5..5`, `a..(b+1)`, `0..10..(1+1)`; rational numbers: `0..100:Rational` — a range of rational numbers.
`..` is the lowest-precedence operator; the ternary form `a..b..c` is the range `a..b` with step `c`.
A range **cannot be an operand** of another range: `(a..b)..c` or `a..(b..c)` is an error.
The default step is **always `+1`**: `a..b` with `a > b` is an empty range. A descending range requires an
**explicit negative step**: `10..0..-1` → 10,9,…,1 (a signed step literal is allowed in the step position).
If `a > b` is known at compile time (numeric-literal boundaries), this is an error by default (`-Wempty-range`);
for boundaries computed at runtime the range is simply empty.
A range element must be an **ordered arithmetic type**: integers (signed and unsigned),
real floats (`Float16/32/64`), `Rational`, `BigInteger`. Non-arithmetic types, `:Any` and complex numbers
are not ranges (a total order is required) — that is an error.

## Arrays (:Array)

One-dimensional arrays are supported by the literals `[1, 2, 3,]` (→ `std::vector<Elem>`), the constructor
`:Array(...)`, access by index `a[i]` and array methods (`count`, `at`, `first`, `push_back`, ...).
Variables with an array type can be created both by value and as reference variables.

The remaining positions of the array can be filled in with the operator `... expr ...` (as the last element) —
the size is taken from the sized target type: `v:Int32[10] := [2, 3, ... 42 ...,];` (see
[Creating values: filling tensors](../operators/create/)).

## Tensors (:Tensor)

`:Tensor` is a built-in (pre-declared) type; its LibTorch implementation is part of the standard
library (module `tensor` in `stdlib.trust`). A program links only the always-built tensor runtime loader (libtrust_tensor.so);
LibTorch itself lives in swappable backend plugins (`libtrust_tensor_torch_<variant>`) that the loader
selects at run time. The compiler always knows the type, and using the provider compiles and links without
any build flag; LibTorch is a runtime dependency of the plugin (its absence surfaces as a plugin load error
at run time, not a build error). The device (CPU/GPU) is chosen automatically (default `auto`: use a GPU if
present, otherwise CPU); the LibTorch location is searched in standard directories and `TRUST_TENSOR_PATH`
(or the `--trust:tensor-path=` option); `--trust:help` lists the system options and the installed backend variants (the same section is printed for `-h`/`--help`).

The type is defined by its element type and dimensions: `:Float32[2,3]` (more than one dimension is
always a tensor). Alternatively `:Tensor[2,3]` infers the dtype from the initializer (element
annotation `1:Float32`, trailing `]: Float32`, or value types). Values can be created by the
constructor `:Float32[2,3](1,2,3,4,5,6)` or by a literal
`m :Tensor[2,3] := [1,2,3,4,5,6,]:Float32`. One-dimensional `:Float32[3]` remains an array.

A tensor can also be initialized from a **string** or a **dict**. A string is a sequence of symbols, so the
tensor is their codes (`"abcd"` → `[97, 98, 99, 100]`); a static target shape is applied as a reshape. A dict
uses nested dicts for the shape (traversed recursively) and converts leaf values to the element type. The
element type comes from the target annotation. Invalid input is an error (no silent fallback).

```python
a :Float32[2,2] := "abcd";          # symbol codes, shape [2,2]
b :Float32[2,2] := ((1,2,),(3,4,),);
```

Supported: indexing `t[i]`, `t[i,j]` (including negative indices), slicing `t[a..b..step]`,
element-wise arithmetic `+ - * /` (tensor⊗tensor with the same dtype and broadcast-compatible shapes,
tensor⊗scalar), comparisons `== != < <= > >=` (an element-wise `:Bool` tensor), logical `&&`/`||` over Bool
tensors, `matmul`, reductions `sum/max/min/mean`, element-wise `abs/neg/exp/log/sqrt`, transforms
`reshape/transpose/flatten/squeeze/unsqueeze`, and the `rank/size/shape/at` methods. Broadcasting unifies
static shapes by the NumPy/torch rule (right-aligned axes; dimensions equal or one of them 1). A whole
tensor is printed to the console (`@print("{}\n", m)` → `tensor(shape=[…], data=[…])`) via a
`std::formatter<trust::Tensor<Elem>>` specialization in the provider header. Sparse tensors
(`:SparseTensor[...]`) are stored in COO form; `toSparse()`/`toDense()` switch the storage layout
(element type and shape are preserved).

```python
m :Float32[2,2] := [1,2,3,4,];
n := m * 2;
x := n[1,-1];      # 8
```

## Indexing

Access to the elements of an array is performed by an integer index starting at 0:

```python
a := [10, 20, 30,];
x := a[0];   # 10
```

`a[i]` is the **single** overloadable indexing operator `_getitem_` (like `[]` in C++/Python): it
works for built-in containers (`:Array`/`:Str`/`:Tensor`) and for user types that declare
`_getitem_`. The arity is overloadable: `_getitem_(i)` — an element, `_getitem_(i, j, …)` — a
multi-index (tensor), `_getitem_(r: Range)` — a slice. Bounds are checked by default; an
out-of-range access throws (checked access `trust::seq_at`).

A negative index counts **from the end** (as in Python/Julia): `a[-1]` is the last element.

A slice `a[i..j]` (a range in the index) for `:Array` and strings yields a **non-owning view** (like
Rust `&v[a..b]`/Go `s[a:b]`); bounds are clamped to `[0, size]`, and a slice step is not supported.
For tensors the index supports `...` (remaining axes) and `_` (`:None` — a new axis) as part of the single
`[]` operator; for `:Array`/strings/dicts `:None` values in the index are not implemented.

## Iterating over collections

Iterating over the elements of an array, range or dictionary is performed by the loop `@while(collection)` with
destructuring of the current element (a ready example — in the
[playground](/en/playground/?file=foreach); more — [Loops](../operators/flow/)).

The standard library provides the single iterator type `Iterator<T>` — a class marked with
`@[dependent@]`. It maps onto C++ `trust::Iterator<T>` — a single type-erased cursor available through
the umbrella module `\std();` (which re-exports `iterator`). The cursor is created from a
Trust object `Iterator(obj)` (through `begin()/end()`) or from a pair of standard C++ iterators
`trust::Iterator<T>(first, last)` (used by code generation, including reverse via `rbegin()/rend()`).
The interface is C++-unified: `*it`, `++it`, `it++`, `--it`, `it--`; completion is checked with
`it.hasNext()` (C++ `explicit operator bool`). Any variable of the type `Iterator<T>` is
automatically dependent on the source object: mutation of the source while the cursor is alive is
the diagnostic `-Wdependent` at the mutation point (see [Control of derived-view invalidation](../safety/dependent/)).
The dependency is released by `it = _;` or by binding it to another source. The attribute is
inherited by derived types (`Iterator<Int32>` and others).

## Links

- [Numbers and tensors](numbers/)
- [Dictionaries and sets](dicts/)
- [Type conversion](type_system/)
- [Type system](type_system/)
