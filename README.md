# cppjavac

A simple Java compiler written in C++ trying to achieve the functionality of original javac while enabling
some interesting compiler extensions, improve performance and better user experience.  
While most of the feature are still not implemented, further development is still on schedule.

## Current status

Current development status of cppjavac

- [x] basic front-end
- [x] lexer (tokenizer)
- [x] parser (Abstract-Syntax-Tree parsing)
- [x] Semantic Analysis (Symbol table, Flow Analysis)
- [ ] Lowering / Desugaring
- [ ] Optimizer (optional)
- [ ] Code Generation (Assembler)
- [ ] Class File Writer
- [ ] Extension implementation

Use experimental `--inspect` or `--compile --no-output` to run semantic analysis. For modules,
use `--inspect --source 9 --module-path <paths>`.

Use experimental `--symbolic-ast` to save the lowered AST with resolved symbols, types,
invocations, constants, and control-flow targets as `.sast` files. The companion
`.sast.java` files show the corresponding lowered code in Java syntax, with
compiler-generated names translated into Java identifiers. To pass a view to
`javac`, save it under the public type's name. Compiler-only operations and
some inferred signatures can require manual adjustments. Set the destination
with `-o <directory>`.

Run the semantic regression suite with Python 3 and a JDK that supports
`--release 8` and `--release 9`.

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
