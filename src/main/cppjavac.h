//
// Created by NHCM on 2026/11/22.
//

#ifndef JAVACOMPILER_JAVACOMPILER_H
#define JAVACOMPILER_JAVACOMPILER_H

#include <string>
#include <string_view>
#include <vector>

#include "Compiler.h"
#include "core/JavacConfig.h"

namespace javac
{
    inline constexpr std::string_view program = "javac";

    inline Compiler* compiler = nullptr;

    inline std::vector<std::string> args;
    inline JavacConfig* config = nullptr;

    inline uint64_t startTime = 0;
    inline uint64_t endTime = 0;

    inline std::string version =
R"(
cppjavac (C Plus Plus Java Compiler)
Version 0.10
Build b0.16
Date 2026-12-29
)";

    inline std::string helpDoc =
R"(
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

)";
}

#endif //JAVACOMPILER_JAVACOMPILER_H
