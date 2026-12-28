---
slug: trustlang-for-cpp-safety
title: "TrustLang — safe C++ without rewriting the project"
date: 2026-12-29
tags: [cpp, safety, trust-lang]
---

TrustLang is a high-level language that transpiles to C++. It does not try to replace C++ and its ecosystem; it fits into it: existing C++ classes, templates and libraries stay in place and can be used inside TrustLang, but now with additional static checks, safe memory management and a convenient syntax.

### Why you cannot simply "improve C++"

C++ is a mature language with a rich history and virtually unlimited capabilities: direct control over memory and object lifetimes, an established ABI, templates, RAII, move semantics and billions of lines of code written over decades. The problem with C++ is not in its capabilities or shortcomings, but [in ordinary economics](/en/blog/comparison/code-safety-economy/).

Any attempt to add safety "inside" C++ runs into [backward compatibility](/en/blog/comparison/cpp-evolution/). Tightening the rules — banning undefined behaviour, making mandatory the memory-management checks that existing code relies on — will inevitably break thousands of libraries that depend on the current behaviour of the language.

Therefore, only things that conflict with almost nothing and affect almost nothing get into new C++ standards quickly. Safety proposals, meanwhile, are discussed for years, and an attempt to introduce a new strict model "in parallel" with the old one not only fails to solve the problem of the code already written, but also further increases the complexity of the language. As a result, C++ is bound by its own principles, and its foundation cannot be changed without breaking backward compatibility.

So I decided to take a different path: not to "improve C++", but to make a new language that is fully compatible with C++. So that one can use the advantages of C++ — its types, ABI, libraries and build tools — without its shortcomings.

And since it is a new language, strict rules can be set right away without breaking existing code. Full compatibility with C++ and its tools also allows a project to be ported gradually: one translation unit, one class or even **one class method** at a time, keeping the old C++ headers, the existing build tools and the associated legacy code.

This is the idea TrustLang is built on: transpilation to C++ is chosen not as a technical detail, but as a way to preserve compatibility with the existing ecosystem while gaining static memory checking, controlled run-time errors instead of UB, a modern type system and a convenient syntax.

Below are the main capabilities, based on the documented facts and the repository examples.

### C/C++ is part of the language, not an external FFI

Full compatibility with the C/C++ ABI and the ability to use existing C++ work are the main difference between TrustLang and other safe languages. In essence, this is the same path C++ itself took (having started as "C with classes"): TrustLang allows existing C++ code to be imported and used on equal terms with an implementation in TrustLang.

A simple example of using C/C++ functions and embedding C++ code:

```trust
#!trustc --run
\\std();

@[ format("printf", 1, 2) @]
printf(fmt:@[ reftype(ptr) @] Char^, ...):Int32 := %printf ...;

$hello := "Hello world!";

printf("%s (size %d)\n", $hello.c_str(), {% $hello.size() %});
```

The native C++ name starts with `%`, a C++ code fragment is written in curly braces with percent signs `{% ... %}`, and attributes use the `@[ ... @]` form. The `#!trustc --run` shebang lets you run the program like an ordinary script: on the first run C++ code is generated and the compiler and linker are invoked, after which a repeated run happens without delay. There is no interpreter — the program is compiled into an executable binary.

For the standard library there are ready-made modules: `\\stdcpp\string();`, `\\stdcpp\vector();`, `\\stdcpp\map();` and others — with the regular C++ ABI (that is, `std::string` in TrustLang and in C++ is one and the same type).

An example of extending existing C++ classes. A new method is added, or **replaces** an existing one, **without changing the definition of the C++ class itself**:

```trust
\\std();
\\stdcpp\string();

std::basic_string:: {
    # New method returns the string wrapped in quotes
    quoted(s: std::string, quote: std::string = "\""): std::string := { return quote + s + quote; };

    @[supersede@] # Replaces an existing method
    empty(s: std::string): Bool := { return false; };
};

@[export("Legacy::echo")@] # Second name for the C++ ABI
legacyEcho(s: std::string): std::string := { return s; };
```

Private class members are unavailable to the extension, and the C++ class and its ABI do not change. This way a large C++ class can be ported **method by method**, immediately making use of all the capabilities that C++ lacks, including named arguments:

```trust
\\stdcpp\string();

s : std::string := "trust";
part : std::string := s.substr(.len = 2, .pos = 1);   # "ru"; C++: (s).substr(1, 2)
```

For generating interface `.src` modules from C++ headers, the distribution includes the `trust-import` utility.

The compiler, linker, debugger and build system stay the same as before. Migration can proceed one module, class or method at a time, and the build can be mixed — using both languages — but with extended capabilities for safe development.

### Safe memory without a garbage collector and without a borrow checker

TrustLang does not try to replicate Rust's ownership model. Instead, it keeps the familiar C++ model of RAII and smart pointers, but makes it mandatory and analysable.

Reference kinds are specified in the type:

| Marker | Meaning                                  | C++ analogue         |
| ------ | ---------------------------------------- | -------------------- |
| `&*`   | shared ownership (reference counter)     | `std::shared_ptr<T>` |
| `&?`   | weak reference to a shared one           | `std::weak_ptr<T>`   |
| `&!`   | exclusive ownership (move-only)          | `std::unique_ptr<T>` |

Memory is released by ordinary RAII, without GC and without non-deterministic pauses. The access synchronization policy **is part of the type's identity**: `@[reftype("shared", AccessMutex)@]` is already a different type, not a manual lock management that lets you forget to lock the mutex.

For interaction with C++ code, invalidation of C++ references is controlled with an attribute (`@[dependent@]`). Smart pointers can be used together with C++ code, while raw C++ pointers `ptr`/`ref`/`rref` are available only locally under the compiler's full control. This "seam" for a safe boundary with C++ solves the classic problem of an invalidated reference or iterator that remains accessible after its source is changed. TrustLang tracks this statically and reports the source change at the point where the data is modified:

```trust
\\std();
\\stdcpp\string();
\\stdcpp\vector();
\\stdcpp\string_view();

@main(): Int32 := {
    s : std::string := "abcdef";
    xs : std::vector<std::string_view> := [:std::string_view(s),];
    s = "changed";        # compiler error: source modified while xs is alive
    return 0;
};
```

Note! **This is not Rust's borrow model!** What is checked is specifically invalidation of a view when its source is mutated or moved, not ownership exclusivity and not borrow transfer.

**Strong cyclic or cross references** in class fields are checked statically: by default this is a **compile error** — a strong reference cycle leads to a memory leak, and such a cycle is broken with a `weak` reference. This behaviour can be controlled either globally — `-Wrecursive-shared=ignore` (or `=warning`) — or locally — by suppressing the warning for a specific field in the class:

```trust
\\mem();

@_OPTION_PUSH_;
@_OPTION_("recursive-shared", "ignore");
:Node ::= :Class{ next : @[reftype("shared")@] Node := _; };
@_OPTION_POP_;
```

The practical consequence: graph structures with shared ownership are a common technique, and that is no reason to class such memory leaks as "normal" behaviour or to give up controlling them.

### Typical sources of UB in C++ become program exceptions

TrustLang follows a principle that distinguishes it from the C++ "zero-cost" philosophy: reliability guarantees are not turned off for the sake of convenience or performance, and relaxation is allowed only when safety is proven.

- **Signed integer overflow** is checked by default (`-foverflow-check`): on overflow this is a program exception, not UB.
- **Type casts are checked against the range:** for values known at compile time this is a compile error, for variables — a run-time error.
- **Division by zero, container bounds, `nullptr` dereference** throw exceptions that can be caught with the regular `try`/`catch`.
- **Stack overflow** can be turned into a catchable `stack_overflow` exception instead of a `segmentation fault` (`@[stack_check@]`, `--stack-check=...` modes). This is an experimental option for specific cases.

### TrustLang vs Rust: what is the real difference?

| Criterion                       | TrustLang                                                                                      | Rust                                                      |
| ------------------------------- | ---------------------------------------------------------------------------------------------- | --------------------------------------------------------- |
| Syntax                          | C++/JS-like, with automatic type inference                                                     | Own syntax; `&`, `mut`, lifetime parameters `'a`, `?`     |
| Memory model                    | The familiar C++ model (`shared`/`weak`/`unique` + RAII)                                       | Ownership and borrowing with a borrow checker             |
| Shared ownership                | Built-in `shared` and `weak` references                                                        | Via `Rc`/`Arc` (+ `RefCell`/`Mutex` for mutation)         |
| Multi-threaded access synchronisation | Part of the type identity; the lock is acquired automatically when a pointer is dereferenced | Only manual access synchronisation mechanisms             |
| Cyclic structures               | Cycles of strong references are checked statically (error by default)                         | `Rc`/`Arc` + `Weak`, and a memory leak is not an error    |
| Boundary with C++               | C++ ABI directly: classes, templates, exceptions, exact C++ export with translation-unit replacement | Mostly `extern "C"` and generated bindings and wrappers   |
| Incremental migration           | One method/class/module at a time in an existing project and in the shared build system        | Usually new code/a crate or rewriting the whole project   |
| The "unsafe" seam with C++      | Local C++ references with static view-invalidation control                                     | `unsafe` blocks                                           |
| Error handling                  | Native C++ exceptions (mutually catchable with C++), `std::optional<T>`                        | `Result<T, E>`, panic                                     |
| Stack overflow                  | Can become a catchable exception                                                               | Abort                                                     |

**Where Rust is objectively stronger:** a mature ecosystem, polished tooling and a large community.

**TrustLang solves a different problem:** it does not require rewriting a project and does not break the connection with the C++ ecosystem. If a project is already written in C++ and cannot be "stopped and rewritten", TrustLang allows checks and a safe memory model to be added gradually — file by file, class by class, or even by replacing one class method at a time — while preserving the C++ ABI and the build process.

The memory model here is closer to what a C++ developer is used to: there is no need to rework the application architecture because of borrow checker limitations, and the associated `unsafe`/`Rc`/`RefCell` are not imposed.

TrustLang does not promise to "replace C++ over a weekend". It keeps the C/C++ ecosystem — classes, templates, ABI, the standard library — and adds on top of it static checking of safe memory handling, an RAII model with explicit `shared`/`weak`/`unique`, view-invalidation control, turning typical UB into catchable exceptions, and extended diagnostics with automatic type inference. The main use case is incremental migration of existing C++ projects, not rewriting all the code from scratch.

### Where to try it

- Website and documentation: <https://trust-lang.net/en/>
- Source code: <https://github.com/afteri-ru/trust-lang/>
- Discussion: <https://www.reddit.com/r/trust_lang/>

The current version is 0.7.1. This is not a production compiler yet: the language is actively evolving, and syntax and semantics may change.
