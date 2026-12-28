---
title: Numbers and tensors
weight: 2
tags: [types, numbers]
params:
  math: true
---

## Integers {#integers}

Integer type names match their bit width: `:Int8`, `:Int16`, `:Int32`, `:Int64`.
During type inference an integer literal gets the smallest signed type that fits its value
(for example `5` → `:Int8`), and a value that does not fit `:Int64` becomes `:BigInteger`.

The literal type can be set by an explicit annotation `literal :Type` (for example `1 :Bool`, `255 :Int16`) —
an out-of-range value is a compilation error.

For interoperability with native C++ code the integer types have unsigned types
(`:UInt8`, `:UInt16`, `:UInt32`, `:UInt64`; second names `:Byte`, `:Word`, `:DWord`, `:DDWord`), used when calling
[native functions](native/). In arithmetic, signed types are preferable — this avoids
the classic problems of unsigned arithmetic (for example subtraction producing a huge "negative"
value).

### Integer overflow control {#overflow}

Arithmetic of signed machine integers (`+`, `-`, `*` and compound `+=`, `-=`, `*=`) is checked for
overflow: the operation result is checked by the built-in function `__builtin_*_overflow`, and on
overflow a **software exception** is thrown instead of undefined behaviour (UB), as in C++.
The option `-foverflow-check` / `-fno-overflow-check` (on by default) controls the overflow check.
Only **signed** machine integers are checked (`:Int8`…`:Int64`).

### Logical type {#bool}

The logical type `:Bool` accepts only the values `0` or `1` (`false`/`true`). It is set apart into a separate
category: the DSL macros `true`/`false`/`yes`/`no` expand into `(1:Bool)`/`(0:Bool)`.
`:Bool` is **comparable** with numbers (the numeric category `kArithmetics`), but **does not take part in numeric arithmetic**:
`+ - *`, compound `+= …` and `++`/`--` over `Bool` are a compilation error (an explicit integer type or an explicit conversion is needed).

## Floating-point numbers {#float}

Floating-point types match their bit width: `:Float16`, `:Float32`, `:Float64` (synonyms
`:Single`, `:Double`). Digits of a number can be separated with an underscore for readability: `10_000`.
Exponential notation allows both a fractional and an integer mantissa: `1.5e-3`, `1e-12`, `2E+3`
(`:Float64`).

## Complex numbers {#complex}

Complex numbers are the built-in template `std::complex<T>` (canonical C++ name, full C++ ABI:
`std::complex<float>`/`std::complex<double>`): `std::complex<Float32>`/`std::complex<Float64>` (second names
`:Complex32`/`:Complex64`); loaded by `\\stdcpp\complex();` (part of `\\std();`).
Methods: `real()`, `imag()`, `norm()`, `conj()`.

## Long and rational numbers with arbitrary precision {#rational}

For arbitrary-precision computation, long integers `:BigInteger` and **rational** `:Rational` numbers are used.
Rational numbers are fractions \( \\frac{m}{n} \), where the numerator *m* is an integer and the denominator *n* is a natural number (greater than zero).

The fraction separator is the backslash: `1\1` — one, `-55\3` — the fraction
\( \\frac{-55}{3} \). Rational arithmetic is built on `:BigInteger` (GMP) and does not lose precision;
mixing with floating-point numbers requires explicit conversion.

### Displaying long numbers {#bigint-display}

The full value of an arbitrary-precision number can be very long. For **display** (in logs,
reports, diagnostics) `:BigInteger` has the method `display(L)` returning a string like
`head...tail (N)`, where `L` is the number of digits at the start and at the end, and `N` is the total number of decimal digits:

```trust
x :BigInteger := 123456789012345678901234567890;
@print("{}", x.display(3));   # 123...890 (30)
```

If there are few digits (`N <= 2L + 1`), the full number is returned. The sign is printed in front, and `N` counts digits without the sign.

The method `display(L)` is intended **for display only**: its result is a string from which the exact
value cannot be recovered. The exact decimal representation is given by ordinary output of the value (`{}` in a format string).

A similar method exists for rational numbers `:Rational`: `display(L)` truncates **each**
component of the fraction independently (numerator and denominator are `:BigInteger`), for example
`123...890 (30)\45...678 (5)`.
