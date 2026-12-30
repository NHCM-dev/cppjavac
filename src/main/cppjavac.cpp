//
// Created by NHCM on 2026/11/22.
//

#include "cppjavac.h"

#include "Compiler.h"
#include "cli/ConfigParser.h"
#include "util/DataUtil.h"
#include "util/PrintUtil.h"

namespace
{
    template<typename Info, typename Option>
    void printOptions(std::span<const Info> options, const std::set<Option>& defaults, Option Info::*id)
    {
        for (const auto& option : options)
        {
            if (defaults.contains(option.*id))
            {
                jcutils::print("(ON) " + std::string(option.name));
            }
        }
        for (const auto& option : options)
        {
            if (!defaults.contains(option.*id))
            {
                jcutils::print(option.name);
            }
        }
    }
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    if (argc <= 1)
    {
        jcutils::printErrorBy("Missing options");
        return -1;
    }

    for (int i = 1; i < argc; i++)
    {
        #ifdef _WIN32
        javac::args.emplace_back(Path(fs::path(argv[i])).string());
        #else
        javac::args.emplace_back(argv[i]);
        #endif
    }

    try
    {
        javac::args = javac::ConfigParser::expandArgumentFiles(javac::args);
    }
    catch (const std::exception& error)
    {
        jcutils::printErrorBy(error.what());
        return -1;
    }

    if (jcutils::contains(javac::args, "--help"))
    {
        jcutils::print(javac::helpDoc);
        return 0;
    }

    if (jcutils::contains(javac::args, "--version"))
    {
        jcutils::print(javac::version);
        return 0;
    }

    if (jcutils::contains(javac::args, "--list-warnings"))
    {
        jcutils::printInfoBy("Warnings (-Wall, -Wextra, -Weverything, -Wunused)");
        for (const auto& warning : javac::warningList)
        {
            const auto group = warning.group == javac::WarningGroup::Default ? "(ON)  "
                : warning.group == javac::WarningGroup::All ? "(all) " : "(extra) ";
            jcutils::print(std::string(group) + "-W" + std::string(warning.name) + "  " + std::string(warning.description));
        }
        return 0;
    }

    if (jcutils::contains(javac::args, "--list-extensions"))
    {
        jcutils::printInfoBy("List of currently supported compiler extensions");
        printOptions(javac::listExtensions(), javac::DefaultExtension, &javac::ExtensionInfo::extension);
        return 0;
    }

    if (jcutils::contains(javac::args, "--list-optimizations"))
    {
        jcutils::printInfoBy("List of currently supported compiler optimizations");
        printOptions(javac::listOptimizations(), javac::DefaultOptimization, &javac::OptimizationInfo::optimization);
        return 0;
    }

    javac::JavacConfig* parsedConfig = nullptr;
    try
    {
        parsedConfig = javac::ConfigParser::parseConfig(javac::args);
        javac::config = parsedConfig;
    } catch (const fs::filesystem_error& e)
    {
        jcutils::printErrorBy(e.what());
        return -1;
    } catch (std::invalid_argument& e)
    {
        delete parsedConfig;
        jcutils::printErrorBy(e.what());
        return -1;
    }

    javac::compiler = new javac::Compiler();
    bool success = success = javac::compiler->run();

    delete javac::compiler;
    delete javac::config;

    return success ? 0 : -1;
}
