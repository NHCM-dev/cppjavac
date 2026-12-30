#include "JarManifest.h"

#include <algorithm>
#include <stdexcept>
#include "main/tool/EncodingTool.h"

namespace javac::bc
{
    static bool alphanumeric(char c)
    {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    }

    static bool sameName(std::string_view a, std::string_view b)
    {
        const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; };
        return std::ranges::equal(a, b, {}, lower, lower);
    }

    void JarManifest::parse(std::string_view input)
    {
        sections.assign(1, {});
        if (input.starts_with("\xef\xbb\xbf"))
            input.remove_prefix(3);
        if (input.contains('\0'))
            throw std::invalid_argument("NUL in JAR manifest");
        bool newSection = false;
        while (!input.empty())
        {
            const auto line = input.substr(0, input.find_first_of("\r\n"));
            input.remove_prefix(line.size());
            if (!input.empty())
                input.remove_prefix(input.starts_with("\r\n") ? 2 : 1);
            if (line.empty())
            {
                newSection = !sections.back().empty();
                continue;
            }
            if (line.front() == ' ')
            {
                if (newSection || sections.back().empty())
                    throw std::invalid_argument("Unexpected JAR manifest continuation");
                sections.back().back().second += line.substr(1);
                continue;
            }
            const auto colon = line.find(": ");
            const auto name = line.substr(0, colon);
            if (colon == std::string_view::npos || name.empty() || name.size() > 70
                || !std::ranges::all_of(name, [](char c) { return alphanumeric(c) || c == '-' || c == '_'; }))
                throw std::invalid_argument("Invalid JAR manifest header: " + std::string(line));
            if (newSection)
            {
                if (!sameName(name, "Name"))
                    throw std::invalid_argument("Expected Name at start of JAR manifest section");
                sections.emplace_back();
                newSection = false;
            }
            auto& section = sections.back();
            if (std::ranges::any_of(section, [&](const auto& pair) { return sameName(pair.first, name); }))
                throw std::invalid_argument("Duplicate JAR manifest header: " + std::string(name));
            section.emplace_back(name, line.substr(colon + 2));
        }
    }

    std::string JarManifest::value(std::string_view name) const
    {
        for (const auto& [key, text] : sections.front())
            if (sameName(key, name))
                return text;
        return {};
    }

    std::string& JarManifest::attribute(std::string_view name)
    {
        auto& main = sections.front();
        for (auto& [key, value] : main)
            if (sameName(key, name))
                return value;
        return main.emplace_back(name, "").second;
    }

    void JarManifest::appendClassPath(const std::vector<Path>& paths)
    {
        if (paths.empty())
            return;
        auto& cp = attribute("Class-Path");
        constexpr std::string_view hex = "0123456789ABCDEF";
        for (const auto& path : paths)
        {
            if (!cp.empty())
                cp += ' ';
            auto value = path.string();
            std::ranges::replace(value, '\\', '/');
            if (path.is_absolute())
                cp += value.starts_with('/') ? "file:" : "file:/";
            for (const unsigned char c : value)
            {
                if (alphanumeric(c) || std::string_view("/:-._~").contains(c))
                    cp += c;
                else
                {
                    cp += '%';
                    cp += hex[c >> 4];
                    cp += hex[c & 15];
                }
            }
        }
    }

    // Manifest continuation lines start with a space which counts towards the 72-byte limit.
    static void appendHeader(std::string& output, const std::string& name, const std::string& value)
    {
        const std::string line = name + ": " + value;
        EncodingTool::utf8ToUtf16(line);
        std::string_view rest(line);
        size_t limit = 72;
        while (rest.size() > limit)
        {
            while ((rest[limit] & 0xc0) == 0x80)
                --limit;
            output += rest.substr(0, limit);
            output += "\r\n ";
            rest.remove_prefix(limit);
            limit = 71;
        }
        output += rest;
        output += "\r\n";
    }

    std::string JarManifest::serialize() const
    {
        std::string output;
        const auto version = value("Manifest-Version");
        appendHeader(output, "Manifest-Version", version.empty() ? "1.0" : version);
        for (const auto& section : sections)
        {
            for (const auto& [name, value] : section)
                if (&section != &sections.front() || !sameName(name, "Manifest-Version"))
                    appendHeader(output, name, value);
            output += "\r\n";
        }
        return output;
    }
}
