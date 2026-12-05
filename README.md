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
.\build\cppc.exe --emit-ast input.cpp
.\build\cppc.exe --emit-ir input.cpp
.\build\cppc.exe --emit-asm input.cpp
```

## Roadmap Status

- **Milestone 1 (Complete)**: End-to-end vertical slice (`int`/`bool`/`void`, expressions, short-circuiting, control flow, recursion, `extern "C"`, Win64 stack & register calling convention, unit + E2E test suites).
- **Upcoming**: Preprocessor, full primitive types & pointers/references/arrays, namespaces & classes with RAII, inheritance & vtables, `auto`/templates/lambdas, IR optimization passes (`-O1`) & linear-scan register allocation.
