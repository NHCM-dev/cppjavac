#include "Warning.h"

#include <stdexcept>
#include <string>

namespace javac
{
    bool matchesWarning(std::string_view name, Warning id)
    {
        const auto& info = warningInfo(id);
        if (name == "everything") return true;
        if (name == "all") return info.group != WarningGroup::Extra;
        if (name == "extra") return info.group == WarningGroup::Extra;
        if (name == "unused") return info.name.starts_with("unused-");
        if (name == "synchronization") return id == Warning::Identity;
        if (name == "deprecated-declarations") return id == Warning::Deprecation;
        if (name == "division-by-zero") return id == Warning::Divzero;
        if (name == "implicit-fallthrough") return id == Warning::Fallthrough;
        if (name == "empty-body") return id == Warning::Empty || id == Warning::EmptyLoop;
        return name == info.name;
    }

    WarningOptions::WarningOptions()
    {
        for (const auto& item : warningList)
            states[static_cast<size_t>(item.id)].enabled = item.group == WarningGroup::Default;
    }

    void WarningOptions::parse(std::string_view option)
    {
        if (option == "-Werror" || option == "-Wno-error")
        {
            errors = option == "-Werror";
            return;
        }
        auto name = option.substr(2);
        if (option == "-w" || name == "none") name = "no-everything";
        if (option == "-W") name = "extra";
        const bool disable = name.starts_with("no-");
        if (disable) name.remove_prefix(3);
        const bool severity = name.starts_with("error=");
        if (severity) name.remove_prefix(6);
        bool matched = false;
        for (const auto& item : warningList)
        {
            if (!matchesWarning(name, item.id)) continue;
            auto& state = states[static_cast<size_t>(item.id)];
            matched = true;
            if (severity)
            {
                state.error = !disable;
                if (!disable) state.enabled = true;
            }
            else state.enabled = !disable;
        }
        if (!matched)
            throw std::invalid_argument("Unknown warning option '" + std::string(option) + "'. See --list-warnings");
    }
}
