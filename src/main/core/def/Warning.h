#pragma once

#include <array>
#include <optional>
#include <string_view>

namespace javac
{
    enum class Warning
    {
#define WARNING(id, name, group, description) id,
#include "Warning.def"
#undef WARNING
        Count
    };

    enum class WarningGroup { Default, All, Extra };

    struct WarningInfo
    {
        Warning id;
        std::string_view name;
        WarningGroup group;
        std::string_view description;
    };

    inline constexpr WarningInfo warningList[] = {
#define WARNING(id, name, group, description) {Warning::id, name, WarningGroup::group, description},
#include "Warning.def"
#undef WARNING
    };

    constexpr const WarningInfo& warningInfo(Warning id) { return warningList[static_cast<size_t>(id)]; }
    bool matchesWarning(std::string_view name, Warning id);

    class WarningOptions
    {
        struct State
        {
            bool enabled = false;
            std::optional<bool> error;
        };
        std::array<State, static_cast<size_t>(Warning::Count)> states{};
        bool errors = false;
    public:
        WarningOptions();
        void parse(std::string_view option);
        [[nodiscard]] bool enabled(Warning id) const { return states[static_cast<size_t>(id)].enabled; }
        [[nodiscard]] bool asError(Warning id) const { return states[static_cast<size_t>(id)].error.value_or(errors); }
    };
}
