//
// Created by NHCM on 2026/11/22.
//

#include "ConfigParser.h"

#include "main/tool/FileIoTool.h"
#include "main/util/DataUtil.h"
#include "main/util/MathUtil.h"

namespace javac
{
    static bool argFileSpace(char ch)
    {
        return ch == ' ' || ch == '\t' || ch == '\f' || ch == '\r' || ch == '\n';
    }

    static void appendArgumentFile(const Path& file, std::vector<std::string>& result)
    {
        const auto bytes = FileIOTool::readUtf8(file);
        std::string_view input(bytes);
        if (input.starts_with("\xef\xbb\xbf"))
            input.remove_prefix(3);

        while (!input.empty())
        {
            if (argFileSpace(input.front()))
            {
                input.remove_prefix(1);
                continue;
            }
            if (input.front() == '#')
            {
                input = input.substr(std::min(input.find_first_of("\r\n"), input.size()));
                continue;
            }

            std::string argument;
            char quote = 0;
            while (!input.empty())
            {
                char ch = input.front();
                if ((!quote && argFileSpace(ch)) || ch == '\r' || ch == '\n')
                    break;
                input.remove_prefix(1);
                if (ch == quote && quote)
                {
                    quote = 0;
                    continue;
                }
                if (!quote && (ch == '\'' || ch == '"'))
                {
                    quote = ch;
                    continue;
                }
                if (quote && ch == '\\' && !input.empty())
                {
                    ch = input.front();
                    input.remove_prefix(1);
                    if (ch == '\r' || ch == '\n')
                    {
                        while (!input.empty() && argFileSpace(input.front()))
                            input.remove_prefix(1);
                        continue;
                    }
                    switch (ch)
                    {
                        case 'n': ch = '\n'; break;
                        case 'r': ch = '\r'; break;
                        case 't': ch = '\t'; break;
                        case 'f': ch = '\f'; break;
                    }
                }
                argument += ch;
            }
            if (quote)
                throw std::invalid_argument("Unterminated quote in argument file \"" + file.string() + "\"");
            result.push_back(smove(argument));
        }
    }

    std::vector<std::string> ConfigParser::expandArgumentFiles(const std::vector<std::string>& args)
    {
        std::vector<std::string> result;
        for (const auto& arg : args)
        {
            if (arg.starts_with("@@"))
                result.push_back(arg.substr(1));
            else if (arg.size() > 1 && arg.front() == '@')
                appendArgumentFile(Path(std::string_view(arg).substr(1)), result);
            else
                result.push_back(arg);
        }
        return result;
    }

    static LangLevel parseLanguageLevel(const std::string& value, bool allowLegacySpelling = false)
    {
        if (allowLegacySpelling && value == "1.8")
            return LangLevel::Eight;
        int level;
        try
        {
            level = jcutils::parseInt(value);
        }
        catch (const std::invalid_argument&)
        {
            throw std::invalid_argument("Cannot parse \"" + value + "\" as integer language level");
        }
        if (const auto supported = parseLangLevel(level))
        {
            return *supported;
        }
        throw std::invalid_argument("Language level \"" + value + "\" is not supported");
    }

    static void appendPaths(std::vector<Path>& destination, std::string_view paths)
    {
        #ifdef _WIN32
        constexpr char separator = ';';
        #else
        constexpr char separator = ':';
        #endif
        while (!paths.empty())
        {
            const std::size_t end = paths.find(separator);
            if (end != 0)
            {
                destination.emplace_back(std::string(paths.substr(0, end)));
            }
            if (end == std::string_view::npos)
            {
                break;
            }
            paths.remove_prefix(end + 1);
        }
    }

    JavacConfig* ConfigParser::parseConfig(const std::vector<std::string>& args)
    {
        if (args.empty())
        {
            throw std::invalid_argument("No arguments given");
        }
        if (jcutils::contains(args, "--help") || jcutils::contains(args, "-help") || jcutils::contains(args, "-?")
            || jcutils::contains(args, "--version") || jcutils::contains(args, "-version")
            || jcutils::contains(args, "--list-extensions")
            || jcutils::contains(args, "--list-optimizations"))
        {
            return nullptr;
        }

        bool outputDirGiven = false;
        bool genDebugGiven = false;
        bool sourceLangGiven = false;
        bool targetLangGiven = false;
        bool releaseGiven = false;
        bool encodingGiven = false;

        opt<JavacAction> action;
        std::vector<Path> srcPaths = {};
        Path outputDir = ".";
        std::vector<Path> classPaths = {};
        std::vector<Path> modulePaths;
        Path includePath = {};
        opt<Path> generatedSourcePath;
        TextEncoding encoding = TextEncoding::UTF8;
        std::set debugs = {DebugInfo::Lines, DebugInfo::Vars, DebugInfo::Source};
        LangLevel sourceLangLevel = LangLevel::Eight;
        LangLevel targetLangLevel = LangLevel::Eight;
        bool verbose = false;
        bool nowarn = false;
        bool noOutput = false;
        auto extensions = DefaultExtension;
        auto optimizations = DefaultOptimization;

        for (std::size_t i = 0; i < args.size(); ++i)
        {
            std::string_view arg = args[i];
            std::string attachedValue;
            const auto equals = arg.find('=');
            const bool attached = equals != std::string_view::npos
                && jcutils::matches(arg.substr(0, equals), "--source-path", "--class-path", "--classpath",
                    "--module-path", "--release", "--source", "--target", "--encoding");
            if (attached)
            {
                attachedValue = arg.substr(equals + 1);
                arg = arg.substr(0, equals);
            }
            const auto argIs = [&arg](auto... spellings) {
                return jcutils::matches(arg, spellings...);
            };

            bool compile = argIs("-c", "--compile");
            bool inspect = argIs("-i", "--inspect");
            bool lexer = argIs("--lex");
            bool parser = argIs("--parse");
            bool classFile = argIs("--class-file");

            if (compile || inspect || lexer || parser || classFile)
            {
                if (action)
                {
                    throw std::invalid_argument("Duplicate compiler action given");
                }
                if (classFile)
                {
                    action = JavacAction::ClassFile;
                } else if (parser)
                {
                    action = JavacAction::Parser;
                } else if (lexer)
                {
                    action = JavacAction::Lexer;
                } else if (inspect)
                {
                    action = JavacAction::Inspect;
                } else
                {
                    action = JavacAction::Compile;
                }
                continue;
            }

            const std::string* nextArg = attached ? &attachedValue
                : (i + 1 < args.size() && !args[i + 1].starts_with('-') ? &args[i + 1] : nullptr);
            const bool hasNextArg = nextArg != nullptr;
            if (arg == "--no-extensions")
            {
                extensions.clear();
                continue;
            }
            if (arg == "--no-optimizations")
            {
                optimizations.clear();
                continue;
            }
            if (arg.starts_with("-ex:") || arg.starts_with("--extension:"))
            {
                extensions.merge(parseExtensions(std::string_view(arg).substr(arg.find(':') + 1)));
                continue;
            }
            if (arg.starts_with("-opt:") || arg.starts_with("--optimization:"))
            {
                optimizations.merge(parseOptimizations(std::string_view(arg).substr(arg.find(':') + 1)));
                continue;
            }
            if (argIs("--source-path", "-sourcepath"))
            {
                if (!hasNextArg)
                {
                    throw std::invalid_argument("No source path given");
                }
                appendPaths(srcPaths, *nextArg);
                i += !attached;
                continue;
            }
            if (argIs("-s"))
            {
                if (!hasNextArg || nextArg->empty())
                {
                    throw std::invalid_argument("No generated source output directory given");
                }
                generatedSourcePath = Path(*nextArg);
                ++i;
                continue;
            }
            if (argIs("-o", "--output-path", "-d", "--directory"))
            {
                if (outputDirGiven)
                {
                    throw std::invalid_argument("Duplicate output path given");
                }
                if (!hasNextArg)
                {
                    throw std::invalid_argument("No output path given");
                }
                outputDir = {*nextArg};
                outputDirGiven = true;
                i += !attached;
                continue;
            }
            if (argIs("-h"))
            {
                if (!includePath.empty())
                    throw std::invalid_argument("Duplicate JNI header output path given");
                if (!hasNextArg || nextArg->empty())
                    throw std::invalid_argument("No JNI header output path given");
                includePath = {*nextArg};
                i += !attached;
                continue;
            }
            if (argIs("-cp", "--class-path", "--classpath", "-classpath"))
            {
                if (!hasNextArg)
                {
                    throw std::invalid_argument("No classpath given");
                }
                appendPaths(classPaths, *nextArg);
                i += !attached;
                continue;
            }
            if (argIs("-p", "--module-path"))
            {
                if (!hasNextArg)
                {
                    throw std::invalid_argument("No module path given");
                }
                appendPaths(modulePaths, *nextArg);
                i += !attached;
                continue;
            }
            const bool allDebug = argIs("-g", "--generate-debug");
            if (allDebug || arg.starts_with("-g:") || arg.starts_with("--generate-debug:"))
            {
                if (genDebugGiven)
                {
                    throw std::invalid_argument("Duplicate debug option given");
                }
                if (!allDebug)
                {
                    debugs = parseDebugInfo(std::string_view(arg).substr(arg.find(':') + 1));
                }
                genDebugGiven = true;
                continue;
            }
            if (argIs("-v", "--verbose", "-verbose"))
            {
                verbose = true;
                continue;
            }

            if (argIs("--nowarn", "-nowarn", "-Xlint:none"))
            {
                nowarn = true;
                continue;
            }

            if (argIs("-noout", "--no-output"))
            {
                noOutput = true;
                continue;
            }

            if (argIs("--release"))
            {
                if (releaseGiven)
                {
                    throw std::invalid_argument("Duplicate --release option");
                }
                if (!hasNextArg)
                {
                    throw std::invalid_argument("No language level given for --release");
                }
                sourceLangLevel = targetLangLevel = parseLanguageLevel(*nextArg);
                releaseGiven = true;
                i += !attached;
                continue;
            }

            if (argIs("--source", "-source"))
            {
                if (sourceLangGiven)
                {
                    throw std::invalid_argument("Duplicate source language level given");
                }
                if (!hasNextArg)
                {
                    throw std::invalid_argument("No source language level given");
                }
                sourceLangLevel = parseLanguageLevel(*nextArg, true);
                sourceLangGiven = true;
                i += !attached;
                continue;
            }

            if (argIs("--target", "-target"))
            {
                if (targetLangGiven)
                {
                    throw std::invalid_argument("Duplicate target language level given");
                }
                if (!hasNextArg)
                {
                    throw std::invalid_argument("No target language level given");
                }
                targetLangLevel = parseLanguageLevel(*nextArg, true);
                targetLangGiven = true;
                i += !attached;
                continue;
            }

            if (argIs("--encoding", "-encoding"))
            {
                if (encodingGiven)
                {
                    throw std::invalid_argument("Duplicate source encoding specification given");
                }
                if (!hasNextArg)
                {
                    throw std::invalid_argument("No source encoding specification given");
                }
                opt<TextEncoding> parsedEncoding = parseEncoding(*nextArg);
                if (!parsedEncoding)
                {
                    throw std::invalid_argument("Cannot parse \"" + *nextArg + "\" as any text encoding");
                }

                encoding = parsedEncoding.value();
                encodingGiven = true;
                i += !attached;
                continue;
            }

            if (arg.starts_with('-'))
            {
                throw std::invalid_argument("Invalid argument \"" + args[i] + "\"");
            }

            Path parsePath = arg;
            srcPaths.push_back(parsePath);
        }

        if (releaseGiven && (sourceLangGiven || targetLangGiven))
        {
            throw std::invalid_argument("--release cannot be combined with --source or --target");
        }
        if (generatedSourcePath)
        {
            const auto status = fs::status(generatedSourcePath->fsPath());
            if (fs::exists(status) && !fs::is_directory(status))
            {
                throw std::invalid_argument("Not a directory: " + generatedSourcePath->string());
            }
        }
        if (!action)
        {
            action = makeOpt(JavacAction::Compile);
        }

        return new JavacConfig{
            .action = action.value(),

            .srcPaths = srcPaths,
            .outputDir = outputDir,

            .classPaths = classPaths,
            .modulePaths = modulePaths,
            .includePath = includePath,

            .encoding = encoding,
            .debugs = debugs,

            .sourceLangLevel = sourceLangLevel,
            .targetLangLevel = targetLangLevel,
            .useReleasePlatform = releaseGiven,

            .verbose = verbose,
            .nowarn = nowarn,
            .noOutput = noOutput,

            .extensions = extensions,
            .optimizations = optimizations
        };
    }

    std::set<DebugInfo> ConfigParser::parseDebugInfo(std::string_view value)
    {
        std::set<DebugInfo> result;

        if (value == "none")
        {
            return result;
        }

        if (value.empty())
        {
            throw std::invalid_argument("Empty debug option");
        }

        while (!value.empty())
        {
            const size_t pos = value.find(',');
            const std::string_view token = value.substr(0, pos);

            if (token == "lines")
            {
                result.insert(DebugInfo::Lines);
            }
            else if (token == "vars")
            {
                result.insert(DebugInfo::Vars);
            }
            else if (token == "source")
            {
                result.insert(DebugInfo::Source);
            }
            else
            {
                throw std::invalid_argument("Invalid debug option: " + std::string(token));
            }

            if (pos == std::string_view::npos)
            {
                break;
            }

            value.remove_prefix(pos + 1);
            if (value.empty())
            {
                throw std::invalid_argument("Empty debug option after comma");
            }
        }

        return result;
    }
} // javac
