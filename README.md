# Crucible (`cppc`)

Crucible (`cppc`) is a from-scratch C++20 compiler written in C++ with zero external dependencies, targeting native Windows x86-64 executables via a custom typed 3-address IR and Intel-syntax assembly backend.

## Architecture

`Source` -> `Lexer` -> `Recursive-Descent + Pratt Parser` -> `AST` -> `Semantic Analysis` -> `Typed 3-Address IR + Verifier` -> `Win64 x86-64 Codegen` -> `MinGW gcc/as` -> `Native .exe`

## Build & Test

Requirements: CMake 3.20+, Ninja, MinGW-w64 (`g++` / `gcc` with C++20 support).

```powershell
cmake -B build -G Ninja -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++
cmake --build build
ctest --test-dir build --output-on-failure
```

## CLI Usage

```powershell
.\build\cppc.exe input.cpp -o app.exe
.\build\cppc.exe -O1 input.cpp -o app.exe
.\build\cppc.exe --emit-ast input.cpp
.\build\cppc.exe --emit-ir -O1 input.cpp
.\build\cppc.exe --emit-asm -O1 input.cpp
```

## Roadmap Status

- **Milestone 1 (Complete)**: End-to-end vertical slice (`int`/`bool`/`void`, expressions, short-circuiting, control flow, recursion, `extern "C"`, Win64 stack & register calling convention, unit + E2E test suites).
- **Milestone 2 (Complete)**: C++ preprocessor (`#define`, `#include`, `#pragma once`, conditionals), full primitive types (`char`, `short`, `long`, `long long`, `unsigned`, `double`), pointers, references, arrays, globals, string literals, `switch`/`case`, variadics, and `<cstdint>`/`<cstdio>`/`<cstdlib>`/`<cstring>`.
- **Milestone 3 (Complete)**: Namespaces, function overloading & default arguments, `struct`/`class` layout, methods, constructors/initializer lists, RAII destructors, `new`/`delete`, operator overloading, and `<iostream>`.
- **Milestone 4 (Complete)**: Single inheritance, virtual dispatch & vtables, `override`, pure virtual/abstract classes, function & class templates (type & non-type parameters, deduction, nested `>>`), `<utility>`, `<vector>`, `enum`/`enum class`, `auto` deduction, range-based `for`, lambdas with captures, and `<algorithm>`.
- **Milestone 5 (Complete)**: `-O1` IR optimization passes (alloca promotion/forwarding, constant folding & algebraic simplification, dead code elimination, CFG simplification) and Win64 CFG-liveness linear-scan register allocation.
- **Milestone 6 (Complete)**: Rvalue references (`T&&`) & reference collapsing, move semantics (`std::move`, move constructors & move assignment, move-only types), `static` local variables (constant & guarded once-init) & `static` class methods, overloaded `operator->`/`operator*`/`operator!`, move-aware `<utility>` & `<vector>`, and new `<string>` (`std::string`) & `<memory>` (`std::unique_ptr`, `std::make_unique`) headers.
