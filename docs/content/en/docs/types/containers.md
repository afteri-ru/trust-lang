---
title: Ranges, arrays and tensors
weight: 11
tags: [types, collections]
draft: true
---

Ranges, arrays and tensors are container (collection) types for working with
sequences and multidimensional data.

## Ranges (:Range) {#range}

A range is a type, a rough analogue of a Python "generator": it yields elements one by one in a given
interval with a given step. In text a range is written with two or three elements separated by two dots:
`1..5` — from one to five (NOT including 5: the half-open `[1, 5)`) with default step 1; the step is given by the third element: `0..10..2`.
A range is **half-open**: `a..b` includes `a` and excludes `b` (like `range` and slices in Python; the slice `a[i..j]` has the same semantics).
Arbitrary **expressions** can be used as bounds and step (not only literals/variables):
`-5..5`, `a..(b+1)`, `0..10..(1+1)`; rational numbers: `0..100:Rational` — a range of rational numbers.
`..` is the lowest-precedence operator; the ternary form `a..b..c` sets the range `a..b` with step `c`.
A range **cannot be an operand** of another range: `(a..b)..c` or `a..(b..c)` is an error.
The default step is **always `+1`**: `a..b` with `a > b` gives an empty range. A reverse range is set by an
**explicit negative step**: `10..0..-1` → 10,9,…,1 (a signed step literal is allowed in the step position).
If `a > b` is known at compile time (the bounds are numeric literals), this is an error by default
(`-Wempty-range`); for bounds computed at run time the range is simply empty.
Range elements can only be **ordered arithmetic types**: integers (signed and unsigned),
reals (`Float16/32/64`), `Rational`, `BigInteger`. Non-numeric types, `:Any` and complex numbers are not
scalars of a range (a total order is required) — this is an error.

## Arrays and vectors (std::array, std::vector) {#arrays}

One-dimensional sequences are represented by TWO different built-in containers, and their C++ representation
is unambiguous (the kind is stored in the type, not in constness):

- `std::vector<Elem>` — dynamic (grow/shrink: `push_back`, `pop_back()`, `resize`, `clear()`, ...).
- `std::array<Elem, N>` — fixed; access/size only (no growth).

Canonical type names are the C++ names of the built-in templates `std::vector<Elem, Alloc>` and `std::array<Elem, N>`
(full C++ ABI; `<vector>`/`<array>` are included on use after loading `\\stdcpp\vector();` / `\\stdcpp\array();`,
part of `\\std();`). `:Vector`/`Vector`/`vector` and `:Array`/`Array`/`array` are second names of the same `TypeId`.

A literal `[1, 2, 3,]` without an explicit type (non-const) → `std::vector`; the fixed annotation `:Elem[N]`
(`v:Int32[10] := [...]`) and the const `:Array^(...)` → `std::array`. The constructor `:std::array(...)` fixes the size
(N = the number of elements in the body), `:std::vector(...)` creates a dynamic container. Index access `a[i]` and common
methods (`size`, `at`, `front()`, `back()`, ...) work for both; growth (`push_back`, `resize`) — only for `std::vector`.
Variables of array type can be created both by value and as reference ones.

The remaining positions of an array can be filled with the operator `... expr ...` (as the last element) —
the size is taken from the sized target type: `v:Int32[10] := [2, 3, ... 42 ...,];` (see
[Value creation: filling tensors](../operators/create/)).

**Literal by target type (target-directed).** A literal `[...]` in a position with a known target (annotation of a
variable/field, assignment, `return`, an argument of a function/method/constructor) is typed by the TARGET:
elements are converted to the target element type (an integer literal that fits the target takes its type),
the empty `[,]` gets the element type of the parameter, a nested literal is supported for
`std::vector<std::vector<T>>`/`std::array<std::array<T,N>,M>`. On an incompatible element — an error (no implicit narrowing).
For a fixed `std::array<Elem,N>` the length WITHOUT a filler must be **exactly `N`** (no cascading
zero-fill): `a : std::array<UInt8,3> := [0xEF, 0xBB, 0xBF,];`; for fewer positions use
`[1, 2, ... 7 ...,]` or `...` (see `operators/create`).

### Migrating C++ `std::vector` {#vector-migration}

Method correspondence for migrating legacy code:

| C++ (`std::vector`) | TrustLang `std::vector<Elem>` |
|---|---|
| `size()`, `empty()`, `at(i)`, `front()`, `back()`, `operator[]` | `size()`, `empty()`, `at(i)`/`v[i]` (checked), `front()`, `back()` |
| `push_back(v)`, `emplace_back(v)` | `push_back(v)`, `emplace_back(v)` |
| `pop_back()` | `pop_back()` |
| `insert(pos, v)` / `erase(pos)` | `insert(pos, v)` / `erase(pos)` (by index, bounds checked: violation — `std::out_of_range`, not UB) |
| `clear()`, `resize(n)`, `reserve(n)`, `assign(n, v)` | `clear()`, `resize(n)`, `reserve(n)`, `assign(n, v)` |
| inserting elements of another vector | a `push_back` loop (recipe below) or `insert` of each element |
| inserting at the beginning | `a.insert(0, v)` (or a new `std::vector` with the element and a copy) |

`insert`/`erase` work by **index** (the iterator forms of `std::vector` are not part of the model).
Recipes:

```trust
# append b to the end of a
i : Int64 := 0;
while (i < :Int64(b.size())) {
    a.push_back(b[:UInt64(i)]);
    i += 1;
};
# insert at the beginning (one by one to preserve order)
a.insert(0, x);
# erase the first element
if (a.size() > 0) { a.erase(0); };
```

Embedded elements with a dependent type (`std::vector<std::string_view>`) are tracked by the dependency checker;
the `@[releases@]` method `clear()` releases the dependency, partial removal (`pop_back()`/`erase`) keeps it.

**Container as a `ref` parameter (C++ `std::vector<...>&`).** For output/mutating parameters
`@[reftype("ref")@]` is used — including on containers (`std::vector<T>`, `Dict`, `OrderedMap<K,V>`) and
generic aliases (`:Ints ::- :std::vector<Int32>` — a second name of the same type):

```trust
\\std();
:Ints ::- :std::vector<Int32>;
appendOne(out: @[reftype("ref")@] Ints, v: Int32) := { out.push_back(v); };

xs : Ints := [1,];
appendOne(xs, 2);        # the mutation is visible to the caller: xs.size() == 2
```

- mutating methods (`push_back`, `erase`, `insert`, element assignment) change the caller's object;
- `*out` is not needed and is forbidden (a native reference addresses the object directly);
- at the call site an lvalue of the same type is required; a temporary container (`appendOne([1,], 2)`) is a semantic
  error `non-const reference parameter ... cannot bind to a temporary` (not a C++ error);
- for reading — the const form `@[reftype("ref")@] Ints^` (`const Ints&`).

### Compile-time data (`@[comptime@]`) {#comptime}

The attribute `@[comptime@]` (the evaluation-time axis) together with `^`/`@[const@]` gives a typed
**data table computed at compile time** — an analogue of X-macro without losing types. The schema is an ordinary
record type; the table is a fixed array of records (`:Elem[N]` works for user types too);
in a module variable `@[comptime@] ^` is generated as C++ `constexpr std::array`, `@[comptime@]`
(without `^`) — as `constinit`; a `@[comptime@]` function (access) — as `consteval`:

```trust
:Row ::= :Class{ str:std::string := _; val:Int32 := _; name:std::string := "default"; };

@[comptime@]
rows^: Row[3] := [               # → constexpr std::array<Row, 3>
    Row("row1", 1, "value"),
    Row("row2", 1),              # name = "default" (a schema default field)
    Row("row3", 3333, "NAME"),
];

@[comptime@]
get_val(n:Int32):Int32 := { return rows[n].val; };   # → consteval
```

The type and argument count of each row are checked at the declaration against the schema; an invalid row is an
error (no silent default). `@[comptime@]` applies to a function/method, a module
variable and a STATIC class member (→ C++ `static constexpr` — a compile-time constant of the type; in the body of a
template such a condition member sets a declarative CONDITION checked at instantiation); on a
non-static field and a local variable it is an error.

Access by a **constant** index to a `@[comptime@]` table is automatically marked by the compiler
`@[inbounds@]`: a direct `[]` is generated (the index is static and in range — the bounds check is redundant).
An index computed at run time keeps checked access (`trust::seq_at`).

A `@[comptime@]` table **with keys** is a dictionary literal (`(name=value, ...)`): its element names
must be **unique** (a repeat is an error). A derived `@[comptime@]` table may refer to
elements of another `@[comptime@]` table by a constant index — recursive tables (both `constexpr`).

## Tensors (:Tensor) {#tensors}

`:Tensor` is a built-in (predeclared) type; the implementation (LibTorch) is part of the standard library
(the `tensor` module in `stdlib.trust`). The program links only the always-built tensor runtime loader (libtrust_tensor.so); LibTorch itself
lives in switchable provider plugins (`libtrust-tensor-torch-<variant>`), which the loader picks at run time.
The type is always known to the compiler, and using the provider compiles and links without build flags;
LibTorch is a runtime dependency of the plugin (without it, launch gives a plugin load error rather than a compile error).
The device (CPU/GPU) is chosen automatically (by default `auto`: if there is a GPU it computes there, otherwise the CPU);
the LibTorch path is looked up in standard directories and `TRUST_TENSOR_PATH` (or the option `--trust:tensor-path=`);
`--trust:help` shows the available system options and installed backend variants (the same section is printed by `-h`/`--help`).

The type is set by the element type and dimensions: `:Float32[2,3]` (more than one dimension —
always a tensor). An alternative — `:Tensor[2,3]` with the dtype inferred from the initializer
(an element annotation `1:Float32`, a trailing `]: Float32`, or value types). A value can be
created by the construct `:Float32[2,3](1,2,3,4,5,6)` or by the literal
`m :Tensor[2,3] := [1,2,3,4,5,6,]:Float32`. The one-dimensional `:Float32[3]` stays an array.

A tensor can be initialised by a **string** or a **dictionary**. A string is a sequence of characters,
so the tensor is their codes (`"abcd"` → `[97, 98, 99, 100]`); the given target shape is applied as a
reshape. A dictionary — nested dictionaries set the shape (recursive traversal), leaves are converted to the
element type. The element type is taken from the target annotation. Invalid input is an error (no silent fallback
value).

```trust
a :Float32[2,2] := "abcd";          # character codes, shape [2,2]
b :Float32[2,2] := ((1,2,),(3,4,),);
```

Supported: indexing `t[i]`, `t[i,j]` (including negative indices), slice `t[a..b..step]`,
elementwise arithmetic `+ - * /` (tensor⊗tensor with the same dtype and broadcast-compatible shapes, tensor⊗scalar),
`matmul`, `sum`, `reshape`, methods `rank/size/shape/at`. Comparisons `== != < <= > >=` give an elementwise
`:Bool` tensor; logical `&&`/`||` are defined over Bool tensors; also `max/min/mean`, `abs/neg/exp/log/sqrt`,
`transpose/flatten/squeeze/unsqueeze`. Broadcasting reduces static shapes by the NumPy/torch rule.
A whole tensor is printed to the console
(`@print("{}", m)` → `tensor(shape=[…], data=[…])`) — via the specialisation `std::formatter<trust::Tensor<Elem>>`
in the provider header. Sparse tensors (`:SparseTensor[...]`) are stored in COO form; `toSparse()`/`toDense()`
switch the storage kind (the element type and shape are preserved).

```trust
m :Float32[2,2] := [1,2,3,4,];
n := m * 2;
x := n[1,-1];      # 8
```

## Indexing {#indexing}

Array elements are accessed by an integer index starting at 0:

```trust
a := [10, 20, 30,];
x := a[0];   # 10
```

`a[i]` is the **single** overloadable indexing operator `_getitem_` (like `[]` in C++/Python): it
works both for built-in containers (`std::array`/`std::basic_string`/`:Tensor`) and for user types
that declare `_getitem_`. The arity is overloadable: `_getitem_(i)` — an element, `_getitem_(i, j, …)` —
a multi-index (tensor), `_getitem_(r: Range)` — a slice. Bounds are checked by default; going out of
the range is an exception (checked access `trust::seq_at`).

A negative index counts **from the end** (as in Python/Julia): `a[-1]` is the last element.

The slice `a[i..j]` (a range in an index) for `std::array` and strings gives a **non-owning view** —
`std::span<const Elem>` (read-only view; TrustLang spelling `std::span<Elem^>`, C++ `std::span<const Elem>`;
an analogue of Rust `&v[a..b]`/Go `s[a:b]`); the bounds are clamped into `[0, size]`, a slice step is not supported.
Materializing the view into an owning `std::vector<Elem>` is done by assignment/initialization (C++ iterator-range
constructor); a mutable `std::span<Elem>` is built from a container explicitly (`:std::span<Int32>(v)`) and allows
writing. The C++ conversion `std::span<T>` → `std::span<const T>` is allowed, dropping const is an error.
For tensors the index supports `...` (the remaining axes) and `_` (`:None` — a new axis) as part of the single
operator `[]`; for `std::array`/strings/dictionaries the value `:None` in an index is not implemented.

## Collection iteration {#iteration}

Iterating over the elements of an array, a range or a dictionary is done by the loop `while(collection)` with
destructuring of the current element (a ready example — in the
[playground](/en/playground/?file=foreach); more — [Loops](../operators/flow/)).

The standard library provides a **family of iterator views** — different types over ONE
type-erased cursor C++ `trust::IteratorCore<T, Cap, Dir>` (available via the umbrella `\std();`, re-export `iterator`).
The kind is set by the PARAMETERS of the single template (there are no wrapper sub-kinds; the parameters are part of the type identity):

| Parameter | Tags |
|---|---|
| `Cap` (capability) | `:ForwardCap`, `:BidirectionalCap`, `:RandomAccessCap` (default) |
| `Dir` (direction) | `:ForwardDir` (default, `begin/end`), `:ReverseDir` (`rbegin/rend`) |

Methods (declared once on the template): `*`, `++`, `at(offset)`, `advance(offset)`, and `--` (on a
forward-only source — fail-closed `std::runtime_error`, no UB); end of traversal is a condition on the
cursor itself `while(it)` (C++ `explicit operator bool`; there is no `hasNext` method). Different `Cap`/`Dir`
are **different types**: forward and reverse cannot be mixed (a compiler error). The template is marked
`@[dependent@]`. A cursor is created by a CTAD constructor from ONE object (`Iterator(v)` deduces the element
from the container `value_type`; `Cap`/`Dir` come from the target type or default): `it : Iterator<:Int32> := Iterator(v);`
(random-access, forward) or `r : Iterator<:Int32, :RandomAccessCap, :ReverseDir> := Iterator(v);` (reverse) —
the pair `begin/end`/`rbegin/rend` is formed inside the constructor, so an "iterator from two different objects"
is inexpressible. While the cursor is alive the source must not be modified — the diagnostic `-Wdependent` at
the mutation point (see [Invalidation control of derived views](../safety/dependent/)). The dependency is
released by `it = _;` or by binding to another source.

### Iteration and algorithms over `std::vector` {#vector-algorithms}

A dynamic `std::vector` is traversed by the same cursor: `it := Iterator(v);` (CTAD deduces the element from `v`),
reverse traversal — `r : Iterator<:Int32, :RandomAccessCap, :ReverseDir> := Iterator(v);` (the single
`Iterator` template, see above; a second traversal way is not introduced).

The standard library provides safe algorithms over `std::vector` (the `algorithm` module,
loaded by `\std();`; the fixed `std::array` has no dynamic API and is traversed by the index `a[i]`):

```trust
v := [3, 1, 2, 2, 1,];
sort(v);            # stable ascending sort
unique(v);           # removes ADJACENT duplicates (after sort -> all duplicates)
reverse(v);          # in-place reversal
i := index_of(v, 2); # index of the first occurrence or -1
has := contains(v, 2);          # whether the value is present
j := find(v, 3);     # index of the first occurrence or -1
sort_by(v, [](a: Int8, b: Int8): Bool { return a > b; });  # by comparator (stable)
v.insert(1, 9);      # positional insertion (bounds checked: std::out_of_range)
v.erase(0);          # removal by position (bounds checked: std::out_of_range)
remove(v, 2);        # remove all occurrences of the value
remove_if(v, [](x: Int8): Bool { return x < 0; });
j := find_if(v, [](x: Int8): Bool { return x == 3; });
c := count(v, 2); n := count_if(v, [](x: Int8): Bool { return x > 1; });
all := all_of(v, [](x: Int8): Bool { return x >= 0; });
```

The sort is stable (`std::stable_sort`) — the order of equal elements is deterministic.

## Standard library C++ containers {#stdlib}

The `\\stdcpp\*;` modules give exact aliases of native C++ templates (no wrapper class is generated; the needed
`<header>` is included on use): `vector`, `deque`, `list`, `forward_list`, `set`, `multiset`, `multimap`,
`unordered_set`, `unordered_map`, `unordered_multiset`, `unordered_multimap`, `stack`, `queue`,
`priority_queue`, and also `map`, `string`, `string_view`, `span`, `expected`, `bitset`, `valarray`. The type is declared as `std::name<...>` (for example
`std::set<Int32>`, `std::unordered_map<std::string, Int32>`), methods are native C++ methods. For
`map`/`unordered_map` — `insert(k, v)`/`emplace(k, v)` (insert if the key is absent) and `find(k)` (`std::optional<V>`,
empty if absent); for `set`/`unordered_set` — `insert(k)`/`emplace(k)`; access — `at`/`count`/`contains`/
`erase`/`[]`. Traversal — a cursor `Iterator<T, Cap, Dir>` from ONE object; the element (`std::pair<const K, V>` for `map`)
is spelled as an explicit type argument: `it := Iterator(m);`.

The `@[dependent@]` marker is put on methods returning a **view/reference to internal data** (`data`, `c_str`):
the resulting variable depends on the source, and mutating the source while the view is alive is diagnosed (`-Wdependent`).

### Type parameters of containers (allocator, functors) {#type-parameters}

The type parameters of container templates **mirror C++**. Defaults are declared in the stdlib models, and only
the **trailing** arguments can be omitted — exactly as in C++:

- sequences (`std::vector`, `std::deque`, `std::list`, `std::forward_list`) — element + **allocator**
  (`std::allocator<Elem>` by default, symmetrical to strings `std::basic_string<Elem, Traits, Alloc>`); `std::vector<Int32>` expands to
  `std::vector<int32_t, std::allocator<int32_t>>`;
- associative (`std::map`/`set`/`unordered_*`) — intermediate **functors** (`std::less`/`std::hash`/
  `std::equal_to`) + allocator: `std::map<K, V>` → `std::map<K, V, std::less<K>, std::allocator<std::pair<const K, V>>>`;
- adapters (`std::stack`/`queue`/`priority_queue`) — the carrier container (`std::deque<T>`/`std::vector<T>`).

Since the parameters are positional, to set **only** the allocator you can repeat the previous defaults explicitly —
`std::map<K, V, std::less<K>, MyAlloc>` (as in C++). `std::array` has no allocator (a fixed array without
dynamic memory) — `std::array<Elem, [N]>` gets no allocator parameter.

### Key constraints and the hashing interface {#key-constraints}

The key of associative containers is checked by the type parameter bounds at the instantiation point
(a compiler error, fail-closed; the bound mechanism — [Type constraints](constraints/#predicates)):

- `map`/`multimap`/`set`/`multiset` — the key is **comparable** (`:IComparable`, C++ `std::less<K>`);
- `unordered_map`/`unordered_set`/… — the key is **hashable and equality-comparable**: the conjunction `(:IEquatable, :IHashable)`
  (in C++ `std::unordered_map` requires BOTH `std::hash<K>` AND `std::equal_to<K>`).

The hashing interface `:IHashable` (requires the method `hash(): UInt64`) and equality `:IEquatable` are declared
in a loadable stdlib module (`\\stdcpp\functional()`), not in the compiler; for built-in types
hashability is an intrinsic capability. A user functor (`Compare`/`Hash`/`KeyEq` with `operator()`,
the system name `_call_`) passed in a container type argument sets the contract itself and lifts the
bound check of key K; without a functor the default key is checked fail-closed (`std::less<K>`/`std::hash<K>`).
The C++ projection of the bound is a delegated check at instantiation by the ACTUAL functor:
`static_assert(trust::is_less_invocable<Compare, K>::value, ...)` / `is_eq_invocable<KeyEq, K>` /
`is_hash_invocable<Hash, K>` (for built-in capabilities without a functor parameter — `is_less_comparable`/
`is_equality_comparable`/`is_hashable`). For a trust class with a public const method `hash(): UInt64`
the compiler generates a specialisation of the imported `std::hash<T>` (in namespace `std`), so the default
`Hash = std::hash<K>` in `std::unordered_map`/`OrderedMap` works without a manual C++ specialisation.

### Bit sets and numeric arrays (`std::bitset`, `std::valarray`) {#bitset-valarray}

`std::bitset<N>` (`\\stdcpp\bitset();`) — a fixed-size bit set `N` (value-NTTP):
`size/count/test/set/reset/flip/all/any/none/to_string/to_ulong/to_ullong`, access `b[i]`; comparison is
via `to_ullong()`/elements (comparison operators with a value-NTTP are not declared).

`std::valarray<T>` (`\\stdcpp\valarray();`) — a numeric array: `size/sum/min/max/resize/shift/cshift`,
element access `v[i]` (native `operator[]`, assignment `v[i] = x`). Generic elementwise arithmetic
operators are not declared (model limitation).

## See also {#see-also}

- [Numbers and tensors](numbers/)
- [Dictionaries and sets](dicts/)
- [Type conversion](concept/)
- [Type system](concept/)
