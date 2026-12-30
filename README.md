# cppjavac

A simple Java compiler written in C++ trying to achieve the functionality of original javac while enabling
some interesting compiler extensions, improve performance and better user experience.

Here is a brief view of the compiler help doc:
```sh
$ cppjavac --help

cppjavac

Usage: javac [action] [options...] [source files...]

Actions:

    -j, --jar <output file>             Compile source files and pack them into a jar file.
                                        If no action is given, the default is --jar out.jar
    -c, --compile                       Compile source files into class files
    -i, --inspect                       Check and lower sources, saving .sast and .sast.java files

(Deprecated actions)
    --lex                               Test lexer functionality and write tokens result
    --parse                             Test parser functionality and write out Abstract Syntax Tree result
    --class-file                        Read .class files and write .classdump listings

Options:

    @<arg file>                         Read compiler arguments from a UTF-8 file.
                                        Nested argument files are not expanded.

    --list-extensions                   List available compiler extensions
    --list-optimizations                List available compiler optimizations
    -ext, --extension:{<name[,name...]>:all}
                                        Enable compiler extensions
    -opt, --optimization:{<name[,name...]>:all}
                                        Enable compiler optimizations
    --no-extension, --no-extensions
                                        Clear enabled extensions
    --no-optimization, --no-optimizations
                                        Clear enabled optimizations

    -s, --source-path <path>            Add source files or directories
    -o, --output-path <path>            Set the output directory

    -cp, --class-path, --classpath <path...>
                                        Add classpath entries
    -mp, --module-path, --modulepath <path...>
                                        Add module path entries

                                        Separate path entries with ; on Windows or : on Linux and macOS.
                                        Quote the list when required by the shell. These three options
                                        may also be repeated.

    -Jmain-class <class>                Set Main-Class (default: the only compiled main, if unique)
    -Jmanifest <file>                   Merge a UTF-8 manifest into the generated manifest
    -Jno-manifest                       Omit META-INF/MANIFEST.MF
    -Jcompress <0-9>                    Set compression level (default: 6, 0 stores entries)
    -Jresource-path <paths>             Include files or directory contents at the JAR root
    -Jadd-resource <paths> [dest]       Include resources under a prefix or rename a single file
                                        Use dest=<name> for ambiguous destinations
    -Jadd-dep <paths>                   Compile against and merge dependency JARs
    -Jmanifest-cp <paths>               Append external paths to the manifest Class-Path
                                        Path lists use the separators above and may be repeated

    -h, --header, --headers <path>      Assign where to generate .h include files for native methods
                                        implementation

    -g, --generate-debug:{lines,vars,source:none}
                                        Generate debug information

    --list-warnings                     List warning names, groups and defaults
    -Wall, -Wextra, -Weverything        Enable standard, additional or all warnings
    -W<name>, -Wno-<name>               Enable or disable a warning or group
    -Werror, -Wno-error                 Treat warnings as errors or restore warnings
    -Werror=<name>, -Wno-error=<name>   Promote or exempt a warning or group
    -Wno-everything, -w                 Disable all warnings

    --source <8-25>                     Set the source language level
    --target <8-25>                     Set the target class file level
    --release <8-25>                    Set source, target, and JDK API level

    --encoding <name>                   Set the source file encoding

    -noout, --no-output                 Disable writing results to files as output
    --version                           Print the compiler version
    --help                              Print this help message
    -v, --verbose                       Print debug information while compiling

Arguments:

    [source files]                      Source files or directories to compile or inspect

```

By default, cppjavac compiles a source tree into `out.jar`.
Use `-j app.jar` to choose a filename or `-c` to write individual `.class` files.

```sh
javac src
java -jar out.jar
```

cppjavac selects the entry point when exactly one compiled class declares a main method.
See [JAR output](docs/Jar.md) for manifests, resources and dependencies,
[Extensions](docs/Extensions.md) for extension syntax,
[Optimizations](docs/Optimizations.md) for optimization options,
[Warnings](docs/Warnings.md) for warning groups, severity and suppression, and
[Some compiler implementation](docs/Implmentations.md) for lowering examples.

## Build

Requires CMake, Ninja and a C++23 toolchain. Run from the repository root.

```sh
cmake --preset <target>
cmake --build --preset <target>
```

Use `release` for a native build, other presets are are `windows-x64`, `windows-arm64`,
`linux-x64`, or `linux-arm64`.

## Test
Run the semantic regression suite with Python 3 and a JDK that supports
`--release 8` and `--release 9`.

```sh
python tests/semantic_smoke.py <cppjavac-executable> <jdk-javac-executable> --jobs 4
```

For the Java 21 differential tests, use a JDK that supports `--release 21`.
The suite compiles each source with both compilers, checks rejected programs
and compares runtime output under `java -Xverify:all`.

```sh
python tests/modern_java_smoke.py <cppjavac-executable> <jdk-javac-executable>
```

Use a JDK supporting both `--release 8` and `--release 21` to run the warning suite.

```sh
python tests/warnings_smoke.py <cppjavac-executable> <jdk-javac-executable>
```

Use JDK 21 or newer for the JAR packaging and launch tests.

```sh
python tests/jar_smoke.py <cppjavac-executable> <jdk-javac-executable>
```
