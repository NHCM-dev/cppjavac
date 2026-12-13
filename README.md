# cppjavac

A simple Java compiler written in C++ trying to achieve the functionality of original javac while enabling
some interesting compiler extensions, improve performance and better user experience.  
While most of the feature are still not implemented, further development is still on schedule.

## Current status

Current development status of cppjavac

- [x] basic front-end
- [x] lexer (tokenizer)
- [x] parser (Abstract-Syntax-Tree parsing)
- [ ] Semantic Analysis (Symbol table, Flow Analysis)
    - [x] Classpath Resolution
    - [x] Type Resolution
    - [ ] Method Overload Resolution — supports fixed arity, boxing, varargs, dependent type bounds,
      functional arguments, and common interface bounds inferred as intersections. Overload candidates
      supply target types to nested calls and to both arms of reference conditionals. Explicit type
      arguments are checked against substituted bounds. General constraint solving and wildcard capture
      are still in progress.
    - [ ] Access Control — checks member visibility, inherited member types, and protected access
      through ordinary and type-variable receivers, including intermediate fields in member access chains.
      Includes protected method references, enclosing instances for inner-class construction, array
      members, overriding visibility and return types, and conflicting interface defaults. Module
      readability and package exports still need access checks.
    - [ ] Definite Assignment Analysis — checks local reads across branches, loops, short circuiting,
      assertions, and exception handling. Blank final fields are tracked through initializer blocks,
      constructor delegation, and normal exits, including early returns and `finally` blocks. The analysis
      also checks local and anonymous class captures, blank final reads through `this`, repeated writes
      in loop conditions, and definite unassignment across constant branches. Unreachable loop bodies
      still need full reachability checks.
    - [ ] Checked Exceptions — checks explicit throws and the exceptions declared by invoked methods
      and constructors against enclosing handlers, `throws` clauses, and lambda target signatures.
      Precise rethrow and exceptions from implicit resource `close()` calls remain in progress.
- [ ] Lowering / Desugaring
- [ ] Optimizer (optional)
- [ ] Code Generation (Assembler)
- [ ] Class File Writer
- [ ] Extension implementation

Run the semantic regression suite with Python 3 and a JDK whose `javac` supports `--release 8`.
The suite compares acceptance with the reference compiler and checks cppjavac diagnostic text.

```sh
python tests/semantic_smoke.py <cppjavac-executable> <jdk-javac-executable> --jobs 4
```

## Build

Requirements:

* CMake 3.21
* C++23 toolchain

| Platform | Toolchain |
| --- | --- |
| Windows | Visual Studio with the Desktop development with C++ workload, or MinGW-w64 with its compiler and build tools on `PATH` |
| Linux | A recent GCC and standard library, plus the system iconv headers and library |
| macOS | A recent Xcode or Xcode Command Line Tools, including Apple Clang and the SDK |

From the repository root, configure and build with your platform's default CMake generator.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

The executable is `build/javac` on Linux and macOS. On Windows it is `build/javac.exe`,
or `build/Release/javac.exe` with the Visual Studio generator.

If you have Ninja, you can use the same release preset on all three platforms.

```sh
cmake --preset release
cmake --build --preset release
```

On Windows, run Ninja with MSVC from a Developer Command Prompt or with MinGW-w64 on `PATH`.
To link the Windows compiler runtime statically, use the `windows-static` preset or pass
`-DCPPJAVAC_STATIC_WINDOWS=ON` when configuring. Use a separate build directory when switching
compilers so each configuration keeps its own CMake cache.
