#ifndef CPPJAVAC_JARMANIFEST_H
#define CPPJAVAC_JARMANIFEST_H

#include "main/core/DataDef.h"

namespace javac::bc
{
    class JarManifest
    {
        using Section = std::vector<std::pair<std::string, std::string>>;
        std::vector<Section> sections{1};

    public:
        void parse(std::string_view input);
        [[nodiscard]] std::string value(std::string_view name) const;
        std::string& attribute(std::string_view name);
        void appendClassPath(const std::vector<Path>& paths);
        [[nodiscard]] std::string serialize() const;
    };
}

#endif
