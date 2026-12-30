//
// Created by NHCM on 2026/11/22.
//

#ifndef JAVACOMPILER_JAVACCONFIG_H
#define JAVACOMPILER_JAVACCONFIG_H

#include "DataDef.h"
#include "def/Extension.h"
#include "def/JavaDef.h"
#include "def/Optimization.h"
#include "def/Warning.h"
#include "def/TextEncoding.h"

namespace javac
{
    enum class JavacAction : uint8_t
    {
        Compile = 0,
        Jar,

        // Experimental actions
        Lexer = 100,
        Parser = 101,
        ClassFile = 102,
        Inspect = 103,
    };

    struct JarResource
    {
        std::vector<Path> paths;
        std::string destination;
    };

    struct JarOptions
    {
        Path output;
        std::string mainClass;
        Path manifest;
        bool noManifest = false;
        unsigned compression = 6;
        std::vector<JarResource> resources;
        std::vector<Path> dependencies;
        std::vector<Path> manifestClassPath;
    };

    struct JavacConfig
    {
        JavacAction action; // Action to do for this current program run

        // Input & Output
        std::vector<Path> srcPaths;
        Path outputDir;
        JarOptions jar;

        // Classpath
        std::vector<Path> classPaths;
        std::vector<Path> modulePaths;

        // Include files
        Path includePath;

        TextEncoding encoding; // Specify encoding of source files
        std::set<DebugInfo> debugs; // output debug information options

        LangLevel sourceLangLevel; // Input source file language level capability
        LangLevel targetLangLevel; // Output class file language level capability
        bool useReleasePlatform;

        bool verbose; // Print debug information during compile or no
        WarningOptions warnings;
        bool noOutput;
        std::set<JavacExtension> extensions;
        std::set<JavacOptimization> optimizations;

        [[nodiscard]] bool hasExtension(JavacExtension extension) const
        {
            return extensions.contains(extension);
        }
    };
}

#endif //JAVACOMPILER_JAVACCONFIG_H
