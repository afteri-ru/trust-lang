---
title: Ranges, arrays and tensors
weight: 11
tags: [types, collections]
---

Ranges, arrays and tensors are container (collection) types for working with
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

## Arrays and vectors (:Array, :Vector)

One-dimensional sequences are represented by TWO distinct built-in containers, and their C++ representation is
unambiguous (the kind is part of the type, not of constness):

- `:Vector<Elem>` — dynamic, C++ `std::vector<Elem>` (grows/shrinks: `push_back`, `pop_back()`, `resize`,
  `clear()`, ...).
- `:Array<Elem, [N]>` — fixed-size, C++ `std::array<Elem, N>`; it has access/size only (no growth).

A literal `[1, 2, 3,]` with no explicit type (non-const) → `Vector`; a fixed annotation `:Elem[N]`
(`v:Int32[10] := [...]`) and the const form `:Array^(...)` → `Array`. The constructor `:Array(...)` fixes the size
(N = number of body elements), `:Vector(...)` creates a dynamic container. Index access `a[i]` and the common
methods (`count`, `at`, `first()`, `last()`, ...) work for both; growth (`push_back`, `resize`) is `:Vector` only.
Variables with an array type can be created both by value and as reference variables.

The remaining positions of the array can be filled in with the operator `... expr ...` (as the last element) —
the size is taken from the sized target type: `v:Int32[10] := [2, 3, ... 42 ...,];` (see
[Creating values: filling tensors](../operators/create/)).

**Target-directed literal.** A literal `[...]` in a position with a known target (variable/field annotation,
assignment, `return`, argument of a function/method/constructor) is typed by the TARGET: elements are adapted to
the target element type (an integer literal that fits the target adopts its type), an empty `[,]` takes the
parameter element type, and nested literals are supported for `Vector<Vector<T>>`/`Array<Array<T,N>,M>`.
Incompatible elements are an error (no implicit narrowing). For a fixed `:Array<Elem,N>` the length WITHOUT a
filler must be **exactly `N`** (no implicit zero-fill): `a : Array<UInt8,3> := [0xEF, 0xBB, 0xBF,];`; for fewer
positions use `[1, 2, ... 7 ...,]` or `...` (see `operators/create`).

### Porting C++ `std::vector` / `Vectorized` {#vector-migration}

Method mapping for legacy code migration:

| C++ (`std::vector` / `Vectorized`) | TrustLang `:Vector<Elem>` |
|---|---|
| `size()`, `empty()`, `at(i)`, `front()`, `back()`, `operator[]` | `size()`, `empty()`, `at(i)`/`v[i]` (checked), `first()`, `last()` |
| `push_back(v)`, `emplace_back(v)` | `push_back(v)`, `emplace_back(v)` |
| `pop_back()` | `pop_back()` |
| `insert(pos, v)` / `erase(pos)` | `insert(pos, v)` / `erase(pos)` (by index, bounds checked: violation is `trust::Error`, not UB) |
| `clear()`, `resize(n)`, `reserve(n)`, `assign(n, v)` | `clear()`, `resize(n)`, `reserve(n)`, `assign(n, v)` |
| `concat(other)` / appending another vector | `push_back` loop (recipe below) or `insert` each element |
| `unshift(v)` / `prepend(v)` | `a.insert(0, v)` (or a new `Vector` with the element plus copying) |

`insert`/`erase` take an **index** (iterator forms of `std::vector` are outside the model).
For `Block::concat`/`unshift`:

```trust
# concat: append b to the end of a
i : Int64 := 0;
while (i < :Int64(b.size())) {
    a.push_back(b[:UInt64(i)]);
    i += 1;
};
# unshift: insert at the front (one by one to preserve order)
a.insert(0, x);
# erase the first element
if (a.size() > 0) { a.erase(0); };
```

Embedded dependent elements (`Vector<StrSpan>`) are tracked by the dependent compiler; the
`@[releases@]` method `clear()` releases the dependency while partial removal (`pop_back()`/`erase`)
keeps it.

**A container as a `ref` parameter (C++ `std::vector<...>&`).** Out/mutating parameters use
`@[reftype("ref")@]` — including containers (`Vector<T>`, `Dict<K,V>`) and generic aliases
(`:Ints ::- :Vector<Int32>` is a second name of the same type):

```trust
:Ints ::- :Vector<Int32>;
appendOne(out: @[reftype("ref")@] Ints, v: Int32) := { out.push_back(v); };

xs : Ints := [1,];
appendOne(xs, 2);        # the caller observes the mutation: xs.size() == 2
```

- mutating methods (`push_back`, `erase`, `insert`, element assignment) change the caller's object;
- `*out` is neither needed nor allowed (the native reference addresses the object directly);
- the call site requires an lvalue of the same type; a temporary container (`appendOne([1,], 2)`) is a
  semantic error `non-const reference parameter ... cannot bind to a temporary` (not a C++ error);
- for read-only access use the const form `@[reftype("ref")@] Ints^` (`const Ints&`).

### Compile-time data (`@[comptime@]`)

The `@[comptime@]` attribute (the computation-time axis) together with `^`/`@[const@]` yields a typed
**data table computed at compile time** — an X-macro analogue with no loss of typing. The schema is an
ordinary record type; the table is a fixed array of records (`:Elem[N]` also works for user types); as a
module variable `@[comptime@] ^` is generated as C++ `constexpr std::array`, `@[comptime@]` (without `^`) as
`constinit`; an `@[comptime@]` function (accessor) as `consteval`:

```python
:Row ::= :Class{ str:String := _; val:Int32 := _; name:String := "default"; };

@[comptime@]
rows^: Row[3] := [               # -> constexpr std::array<Row, 3>
    Row("row1", 1, "value"),
    Row("row2", 1),              # name = "default" (schema default field)
    Row("row3", 3333, "NAME"),
];

@[comptime@]
get_val(n:Int32):Int32 := { return rows[n].val; };   # -> consteval
```

The type and arity of each row are checked against the schema at declaration; an invalid row is an error
(no silent default). `@[comptime@]` applies to a function/method, a module variable and a STATIC class
member (→ C++ `static constexpr` — a type-level compile-time constant; in a template body such a
member-condition declares a CONDITION verified at instantiation); on a non-static field and a local
variable it is an error.

Accessing a `@[comptime@]` table by a **constant** index is automatically marked `@[inbounds@]`: a direct
`[]` is generated (the index is static and in range, so the bounds check is redundant). An index computed
at runtime keeps the checked access (`trust::seq_at`).

A `@[comptime@]` **table with keys** is a `Dictionary` literal (`(name=value, ...)`): its element names
must be **unique** (a duplicate is an error). A derived `@[comptime@]` table may reference elements of
another `@[comptime@]` table by a constant index — recursive tables (both are `constexpr`).

## Tensors (:Tensor)

`:Tensor` is a built-in (pre-declared) type; its LibTorch implementation is part of the standard
library (module `tensor` in `stdlib.trust`). A program links only the always-built tensor runtime loader (libtrust_tensor.so);
LibTorch itself lives in swappable provider plugins (`libtrust-tensor-torch-<variant>`) that the loader
selects at run time. The compiler always knows the type, and using the provider compiles and links without
any build flag; LibTorch is a runtime dependency of the plugin (its absence surfaces as a plugin load error
at run time, not a build error). The device (CPU/GPU) is chosen automatically (default `auto`: use a GPU if
present, otherwise CPU); the LibTorch location is searched in standard directories and `TRUST_TENSOR_PATH`
(or the `--trust:tensor-path=` option); `--trust:help` lists the system options and the installed provider variants (the same section is printed for `-h`/`--help`).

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

Iterating over the elements of an array, range or dictionary is performed by the loop `while(collection)` with
destructuring of the current element (a ready example — in the
[playground](/en/playground/?file=foreach); more — [Loops](../operators/flow/)).

The standard library provides a **family of iterator kinds** — distinct types over ONE type-erased
C++ cursor `trust::TIterator<T>` (available through the umbrella module `\std();`, re-exporting `iterator`).
A kind fixes the direction and the set of available methods (a type error instead of a runtime branch):

| Kind | Methods | Sources |
|---|---|---|
| `IterForward<T>` | `*`, `++`, `hasNext` | forward-only (`std::forward_list`) |
| `IterBidirectional<T>` | + `--` | `std::list`, `std::set`, … |
| `IterRandomAccess<T>` | + `at(offset)`, `advance(offset)` | `:Vector`, `std::vector`, `std::deque` |
| `IterReverseBidirectional<T>` | like bidirectional, `++` goes backward | `rbegin` of bidirectional containers |
| `IterReverseRandomAccess<T>` | like random-access, `++` goes backward | `rbegin` of `:Vector`/`std::deque` |

All kinds are marked `@[dependent@]`. A cursor is created by a **kind constructor** from **ONE** object:
`IterRandomAccess(v)` (forward) or `IterReverseRandomAccess(v)` (reverse) — the `begin/end`/`rbegin/rend`
pair is formed inside the constructor, so "an iterator from two different objects" is unrepresentable. The
element type is deduced automatically (CTAD from the container's element); no explicit annotation is needed.
The interface is: `*it`, `++it`, `it++`, `--it`, `it--` (where the kind permits); completion is the cursor
condition `while(it)` (C++ `explicit operator bool`; there is no `hasNext`). The forward and reverse
directions and different kinds are **distinct types**: they cannot be mixed or assigned (an compiler error).
While the cursor is alive the source must not be changed — the diagnostic `-Wdependent` at the mutation point
(see [Control of derived-view invalidation](../safety/dependent/)). The dependency is released by `it = _;` or
by binding it to another source.

### Traversal and algorithms over `:Vector`

A dynamic `:Vector` is traversed with the same cursor: `it := IterRandomAccess(v);` (the element is deduced
from `v`); reverse traversal is `IterReverseRandomAccess(v)` (the single `trust::TIterator` mechanism, see
above; no second traversal mechanism is introduced).

The dynamic `:Vector` is traversed by the same cursor: `it := begin(v);` — `begin(v)` returns
`Iterator<Elem>` (the single `trust::TIterator` mechanism, see above; no second traversal is introduced).

The standard library provides safe algorithms over `:Vector` (module `algorithm`, loaded by `\std();`;
the fixed-size `:Array` has no dynamic API and is traversed by index `a[i]`):

```python
v := [3, 1, 2, 2, 1,];
sort(v);            # stable ascending sort
unique(v);           # removes ADJACENT duplicates (after sort → all duplicates)
reverse(v);          # in-place reversal
i := index_of(v, 2); # index of the first occurrence, or -1
has := contains(v, 2);          # whether the value is present
j := find(v, 3);     # index of the first occurrence, or -1
sort_by(v, [](a: Int8, b: Int8): Bool { return a > b; });  # by comparator (stable)
v.insert(1, 9);      # positional insert (bounds-checked: trust::Error)
v.erase(0);          # positional erase (bounds-checked: trust::Error)
remove(v, 2);        # remove all occurrences of the value
remove_if(v, [](x: Int8): Bool { return x < 0; });
j := find_if(v, [](x: Int8): Bool { return x == 3; });
c := count(v, 2); n := count_if(v, [](x: Int8): Bool { return x > 1; });
all := all_of(v, [](x: Int8): Bool { return x >= 0; });
```

The sort is stable (`std::stable_sort`) — the order of equal elements is deterministic ([determinism.reproducibility]).

## C++ Standard Library Containers

Modules `\\stdcpp\*;` provide exact aliases of native C++ templates (NO wrapper class is generated; the
required `<header>` is included on use): `vector`, `deque`, `list`, `forward_list`, `set`, `multiset`,
`multimap`, `unordered_set`, `unordered_map`, `unordered_multiset`, `unordered_multimap`, `stack`, `queue`,
`priority_queue`, plus `map`, `string`, `string_view`. A type is declared as `std::name<...>` (e.g.
`std::set<Int32>`, `std::unordered_map<StrChar, Int32>`); methods are native C++ methods. For
`map`/`unordered_map` — `insert(k, v)`/`emplace(k, v)` (insert if the key is absent) and `find(k)`
(`Optional<V>`, empty if absent); for `set`/`unordered_set` — `insert(k)`/`emplace(k)`; access —
`at`/`count`/`contains`/`erase`/`[]`. Traversal — a view-cursor kind `Iter*` created from ONE object;
the element (`std::pair<K,V>` for `map`) is deduced from the container's declared `value_type`:
`it := IterBidirectional(m);`.

The `@[dependent@]` marker is placed on methods returning a **view/reference to internal data** (`data`, `c_str`):
the resulting variable depends on the source, and mutating the source while a live view exists is diagnosed
(`-Wdependent`).

### Container template parameters (allocator, functors)

Container template parameters **mirror C++** ([naming.generic-vs-concrete]). Defaults are declared in the stdlib models, and only
**trailing** arguments may be omitted — exactly as in C++:

- sequences (`std::vector`, `std::deque`, `std::list`, `std::forward_list`) — element + **allocator**
  (`std::allocator<Elem>` by default, symmetric to strings `Str<Elem, Alloc>`); `Vector<Int32>` expands to
  `std::vector<int32_t, std::allocator<int32_t>>`;
- associative containers (`std::map`/`set`/`unordered_*`) — intermediate **functors** (`std::less`/`std::hash`/
  `std::equal_to`) + allocator: `std::map<K, V>` → `std::map<K, V, std::less<K>, std::allocator<std::pair<const K, V>>>`;
- adaptors (`std::stack`/`queue`/`priority_queue`) — the underlying container (`std::deque<T>`/`std::vector<T>`).

Because the parameters are positional, to specify **only** the allocator you repeat the earlier defaults explicitly —
`std::map<K, V, std::less<K>, MyAlloc>` (as in C++). `std::array` has no allocator (a fixed-size array with no
dynamic storage) — `Array<Elem, [N]>` takes no allocator parameter.

### Key constraints and the hashing interface

The key of an associative container is checked by type-parameter bounds at the instantiation site
(compiler error, fail-closed; the bound mechanism — [Type constraints](constraints/#builtin-interfaces)):

- `map`/`multimap`/`set`/`multiset` — the key is **comparable** (`:IComparable`, C++ `std::less<K>`);
- `unordered_map`/`unordered_set`/… — the key is **hashable and equality-comparable**: the conjunction
  `(:IEquatable, :IHashable)` (in C++ `std::unordered_map` requires BOTH `std::hash<K>` and `std::equal_to<K>`).

The hashing interface `:IHashable` (requires a `hash(): UInt64` method) and equality `:IEquatable` are declared
in a loadable stdlib module (`\stdcpp\key_constraints()`), not in the compiler; for built-in types hashability
is an intrinsic capability. A user-supplied functor (`Compare`/`Hash`/`KeyEq` with `operator()`, system name
`_call_`) in a container template argument supplies the contract itself and lifts the bound check on key K;
without a functor the default key is checked fail-closed (`std::less<K>`/`std::hash<K>`). The C++ projection of
the bound is a delegated assertion on the ACTUAL functor at instantiation:
`static_assert(trust::is_less_invocable<Compare, K>::value, ...)` / `is_eq_invocable<KeyEq, K>` /
`is_hash_invocable<Hash, K>` (for built-in capabilities without a functor parameter — `is_less_comparable`/
`is_equality_comparable`/`is_hashable`). For a trust class with a public const `hash(): UInt64` method the code
generator generates a specialization of the imported `std::hash<T>` (in namespace `std`), so the default
`Hash = std::hash<K>` in `std::unordered_map`/`OrderedMap` works without manual C++ specialization.

## Links

- [Numbers and tensors](numbers/)
- [Dictionaries and sets](dicts/)
- [Type conversion](concept/)
- [Type system](concept/)
