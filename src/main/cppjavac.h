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
cppjavac for Java 8
Version 0.7
Build b0.13
Date 2026-12-22
)";

    inline std::string helpDoc =
R"(
cppjavac

Usage: javac [action] [options...] [source files...]

Actions:

    -c, --compile                  Compile source files into class files.
                                   If no action is given, --compile will be
                                   the default action
    -i, --inspect                  Check and lower sources, saving .sast and
                                   .sast.java files

(Deprecated actions)
    -l, --lex                      Test lexer functionality and write tokens
                                   result
    -p, --parse                    Test parser functionality and write out
                                   Abstract Syntax Tree result
    -b, --class-file               Read .class files and write .classdump
                                   listings

Options:

    @<arg file>                    Pass in compiler arguments from text file,
                                   cannot use @<arg file> in the text file
                                   passed in as argument

    -ex, --extension:{<name[,name...]>:all}
                                   Enable compiler extensions
    -opt, --optimization:{<name[,name...]>:all}
                                   Enable compiler optimizations

    --no-extensions                Clear enabled extensions
    --no-optimizations             Clear enabled optimizations

    -s, --source-path <path>       Add source paths
    -o, -d, --output-path, --directory <path>
                                   Set the output directory

    -cp, --class-path, --classpath <path...>
                                   Add classpath entries
    --module-path <path...>        Add module path entries

                                   Separate path entries with ; on Windows
                                   or : on Linux and macOS. Quote the list
                                   when required by the shell. These three
                                   options may also be repeated.

    -h <path>                      Assign where to generate .h include
                                   files for native methods implementation

    -g, --generate-debug:{lines,vars,source:none}
                                   Generate debug information
    -v, --verbose                  Print debug information while compiling

    --list-extensions              List available compiler extensions
    --list-optimizations           List available compiler optimizations
    --no-output                    Disable writing results to files as output

    --source <language level>      Set the source language level
    --release <8|9>                Set source, target, and JDK API level
    --target <language level>      Set the target class file level
    --encoding <encode>            Set the source file encoding
    --nowarn                       Suppress compiler warnings
    --version                      Print the compiler version
    --help                         Print this help message

Arguments:

    [source files]                 Source files or directories to compile
                                   or inspect

)";
}

#endif //JAVACOMPILER_JAVACOMPILER_H
