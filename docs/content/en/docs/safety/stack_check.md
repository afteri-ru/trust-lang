---
title: Stack overflow protection (stack check)
tags: [safety, stack-check, recursion]
description: >
    Turning stack overflow into a catchable exception instead of an abnormal termination
weight: 60
---

*TrustLang* has built-in [stack overflow protection](https://github.com/afteri-ru/stack-check). Before calling a protected function the free space on the thread stack is checked, and if it is insufficient — instead of an abnormal termination of the whole application (`segmentation fault`) a **software exception `stack_overflow`** is created, which can be caught and handled inside the application, and then the program continues.

This is an experimental option for a specific use, for example for controlling stack overflow in recursive algorithms.
Although using it is not recommended, since recursion control is built into the static analyzer,
and stack guard pages always exist and have zero overhead when used.

Examples of stack protection from overflow can be seen in the playground: [recursive Fibonacci computation](/en/playground/?file=fibonacci) and [recursive primality check](/en/playground/?file=prime).
