---
title: Type system
weight: 1
tags: [types, oop, collections, generics]
---

## Principles {#principles}

*TrustLang* has a **closed type system**: every new data type necessarily inherits from
(extends) one of the existing types. This resembles the `Object` model in Java, but without physical
inheritance (without boxing simple types into objects).
This approach is the basis for [generic programming](generics/), where a derived type inherits the set of operations of the "parent" type
and keeps working with all its descendants.

A type name starting with a colon (for example `:Int32`) is given after an identifier.
A type can be specified explicitly or inferred automatically.

Automatic type conversion is possible only between compatible types, otherwise an
explicit [type conversion](#conversion) is required.

## Type categories {#categories}

Data types are divided into **simple** (scalar, non-extensible) and **compound**
(container and user-defined) ones. A summary by category (details — on the corresponding
pages of the section):

| Category | Types | Page |
|---|---|---|
| Integers | `:Int8`…`:Int64`, unsigned `:UInt8`…`:UInt64` (second names `:Byte`, `:Word`, `:DWord`), `:Bool` | [Numbers and tensors](numbers/) |
| Floating-point | `:Float16`, `:Float32`, `:Float64` | [Numbers and tensors](numbers/) |
| Arbitrary precision | rational `m\n` and `:BigInteger` (GMP) | [Numbers and tensors](numbers/) |
| Optional | `std::optional<T>` — canonical C++ name (second names `Optional`, `optional`), declaration marker `x? : T` | [Optional values](optional/) |
| Strings | `:std::string` (UTF-8), `:std::u8string/16/32`, `:std::wstring`, `:std::basic_string<TChar>` (chosen by the program) | [Character strings](strings/) |
| Sequences | `std::vector<Elem>` (dynamic; second names `:Vector`, `Vector`, `vector`), `std::array<Elem, N>` (fixed; second names `:Array`, `Array`, `array`) — built-in C++ templates (full C++ ABI) | [Ranges, arrays and tensors](containers/) |
| Ranges | `:Range<Elem>` — trust type (no direct C++ stdlib analogue) | [Ranges, arrays and tensors](containers/) |
| Dictionaries | `:Dict` (second name `:Dictionary`; positional and named elements; trust type) | [Dictionaries and sets](dicts/) |
| User-defined | enumerations `:Enum`, variants `:Variant`, language tuple `:Tuple` (named fields), C++ template `std::tuple<T...>` (`<tuple>`), aliases `::=` (a new type) and `::-` (a second name of an existing one) | [Dictionaries and sets](dicts/) |
| Classes and records | `:Struct` (strictly POD), `:Class` (inheritance, visibility, nested types, virtual methods), class extension | [Classes](class/) |
| Functions | free functions and methods, named/optional parameters, purity attributes, type sets, lambdas, coroutines, overloading | [Functions](funcs/) |
| Native | import and forward declaration of C/C++ types and templates | [Native types](native/) |

Variables may store a value directly or be **reference** types — see [Memory management](../safety/memory/).

## Correspondence with C++ stdlib types {#cpp-stdlib}

When a type has a direct analogue in the C++ standard library, TrustLang uses its canonical C++ name and
full C++ ABI (a base class/template with a method list and no wrappers; error handling uses standard
exceptions). Trust identity is kept only for more functional types and types with no direct std analogue
(with C++ generation where possible).

| TrustLang | C++ stdlib (full ABI) |
|---|---|
| `std::string`, `std::wstring`, `std::u8string`/`u16string`/`u32string`, `std::basic_string<TChar>` | `std::basic_string<CharT, Traits, Alloc>` |
| `std::string_view` (`std::basic_string_view`) | `std::basic_string_view<CharT, Traits>` |
| `std::vector<Elem>` | `std::vector<Elem, Alloc>` |
| `std::array<Elem, N>` | `std::array<Elem, N>` |
| `std::optional<T>` (C++17; C++11/14 use the trust implementation `trust::Optional<T>`/`trust::nullopt`, error `trust::BadOptionalAccess`) | `std::optional<T>` |
| `std::expected<T, E>` (C++23; C++11..20 use the trust implementation `trust::Expected<T,E>`/`trust::Unexpected<E>`, error `trust::BadExpectedAccess<E>`) | `std::expected<T, E>` |
| `std::bitset<N>` | `std::bitset<N>` |
| `std::valarray<T>` | `std::valarray<T>` |
| `:Function<:Ret, :Args...>` (function value type) | `std::function<Ret(Args...)>` |
| `std::pair<A,B>`, `std::tuple<...>` | `std::pair`, `std::tuple` |
| `std::map`/`std::set`/`std::unordered_*`/`std::deque`/`std::list`/`std::stack`/`std::queue` | the same C++ classes (`std::map<K,V>::value_type` = `std::pair<const K, V>`) |
| `std::span<Elem>` (mutable), `std::span<Elem^>` = `std::span<const Elem>` (read-only slice view) | `std::span<Elem>`, `std::span<const Elem>` |
| `std::atomic<T>` (second names `Atomic`/`atomic`) | `std::atomic<T>` |
| `shared<T>`, `weak<T>`, `unique<T[,D]>` (ownership reference kinds) | `std::shared_ptr<T>`, `std::weak_ptr<T>`, `std::unique_ptr<T[,D]>`; synchronized — `trust::AccessShared`/`trust::Weak<AccessShared>` (see [Memory management](../safety/memory/)) |
| `std::chrono::steady_clock::time_point`, `std::chrono::system_clock::time_point` (clock member types) | the same nested types |
| `std::uniform_int_distribution<T>`, `std::uniform_real_distribution<T>` | the same `<random>` templates |
| `std::ratio<Num,Den>`, `std::kilo`/`std::milli`/… | the same `<ratio>` template and names |
| `std::chrono::duration<Rep,Period>`, `std::chrono::nanoseconds`/`milliseconds`/`seconds`/… | the same `<chrono>` |
| `std::numeric_limits<T>` | the same `<limits>` |
| `std::exception_ptr`, `std::current_exception`, `std::rethrow_exception` | `<exception>` |
| `std::reference_wrapper<T>`, `std::ref`/`std::cref` | `<functional>` |
| `std::complex<Float32/Float64>` (second names `Complex32`/`Complex64`) | `std::complex<float/double>` |
| `std::exception` (second names `Exception`/`exception`), `std::runtime_error`, `std::out_of_range`, `std::bad_cast`, `std::bad_optional_access`, `std::bad_expected_access<E>`, `std::bad_alloc`, `std::format_error`, `std::filesystem::filesystem_error`, … | the same C++ exceptions |
| `:Enum` (integral values) | C++ `enum`; otherwise `trust::Enum` (trust identity) |
| `:Tuple` (language tuple with named fields) | `std::tuple<...>` (trust identity; positional `std::tuple<T...>` is a separate C++ template from `<tuple>`) |
| `:BigInteger`, `:Rational`, `:Dict`, `:OrderedMap`, `:Range`, `:Tensor`, `Iterator`, `IntrusivePtr`, `AccessShared` | trust identity (no direct std analogue; C++ generation where possible) |
| `:Any`, `:Variant`, `:MetaInfo`, `:TypeInfo` | trust identity: functionally broader than the direct std analogues (`std::any` is a storage branch of `trust::Any`; `std::variant` is the `:Variant` carrier; `std::type_info` is a field of `trust::RuntimeTypeInfo`; `std::meta::info` is the analogue of `:MetaInfo`) |
| `PThread`, `ThreadJob`, `ThreadAttributes`, `AsyncTask`, `SyncGenerator`/`AsyncGenerator`, `AsyncPool`, `AsyncMutex` | trust identity by design (implemented by the language: `@[thread@]` contract, access policies, `ThreadJob` error delivery) |

Second names (`:Vector`/`Vector`, `:Array`/`Array`, `std::optional` → `Optional`/`TOptional`, `:Byte`/`:Word`/`:DWord`, `:Single`/`:Double`, `:Dictionary`, `:Complex32`/`:Complex64`, `Exception`) are the same `TypeId`, not separate types; canonical std names are used in examples and tables. Errors use standard C++ exceptions (`std::format` and the dynamic format string → `std::format_error`, printf style → `std::runtime_error`).

**C++11 fallback:** when the target standard is below the one a std entity requires, the same entity binds to the trust implementation (the same `TypeId`, companion header): `std::optional`/`std::expected` (`trust::Optional`/`trust::Expected`), `std::string_view` (`trust::StringView`), `std::span` (`trust::Span`), `std::format`/`std::format_error` (`trust::format`/`trust::FormatError`; `{}`/`{N}` fields, a format specifier is fail-closed), `std::filesystem` (`trust::Path`/`trust::FilesystemError`/`trust::fs*`). Under a standard where the std entity exists, it is strictly the canonical std type (full ABI). The dynamic format string (`trust::formatDynamic`) and `@print` require C++20.

**Trust-identity decisions:** threads, async and synchronization are implemented by the language means (`@[thread@]` contract, access policies, `ThreadJob` error delivery), so they stay trust identity by design. Stream classes (`<iostream>`, `<sstream>`, `<ios>`) and `std::initializer_list` are not introduced: the language has no stream I/O operators, and an initialization list is expressed by the literal syntax.

## Explicit type conversion {#conversion}

Explicit conversion is performed by calling a function with the target type name.

```trust
f := 3.14;          # Automatic type inference
b := 1:Bool;        # Explicit type annotation

# Explicit type conversion
n := :Int32(3.14);  # floating point → integer
b := :Bool(5);      # number → logical (0/1)
f := :Float64(n);   # integer → floating point
```

The conversion is performed **with range checking**: if the value does not fit the target type,
an error occurs — both at compile time for known values and at run time for
variables.

## Type operations {#operations}

The various operations on types and their use for type constraints are described in the section [type constraints](constraints/).
