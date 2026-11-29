//
// Created by NHCM on 2026/11/25.
//

#include "ParserUtil.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <limits>

#ifdef __APPLE__
#include <cerrno>
#include <cmath>
#include <stdlib.h>
#include <type_traits>
#include <xlocale.h>
#endif

#include "main/tool/EncodingTool.h"
#include "main/util/MathUtil.h"

namespace jcutils
{
    static bool hasLongSuffix(std::u16string_view str)
    {
        return str.ends_with(u'l') || str.ends_with(u'L');
    }

    static std::string normalizeNumber(std::u16string_view str)
    {
        auto number = EncodingTool::utf16ToUtf8(str);
        std::erase(number, '_');
        return number;
    }

    std::expected<javac::jlong, NumberLiteralError> int64FromString(std::u16string_view str)
    {
        const bool negative = str.starts_with(u'-');
        if (negative || str.starts_with(u'+'))
        {
            str.remove_prefix(1);
        }
        if (!isInteger(str))
        {
            return std::unexpected(NumberLiteralError::Invalid);
        }

        const bool wide = hasLongSuffix(str);
        if (wide)
        {
            str.remove_suffix(1);
        }

        int base = 10;
        if (str.starts_with(u"0x") || str.starts_with(u"0X"))
        {
            base = 16;
            str.remove_prefix(2);
        }
        else if (str.starts_with(u"0b") || str.starts_with(u"0B"))
        {
            base = 2;
            str.remove_prefix(2);
        }
        else if (str.size() > 1 && str.front() == u'0')
        {
            base = 8;
        }

        const auto number = normalizeNumber(str);
        const auto end = number.data() + number.size();
        std::uint64_t magnitude = 0;
        const auto result = std::from_chars(number.data(), end, magnitude, base);
        const std::uint64_t signedMax = wide
            ? std::numeric_limits<std::int64_t>::max() : std::numeric_limits<std::int32_t>::max();
        const std::uint64_t limit = base == 10 ? signedMax + negative
            : (wide ? std::numeric_limits<std::uint64_t>::max() : std::numeric_limits<std::uint32_t>::max());
        if (result.ec == std::errc::result_out_of_range || magnitude > limit)
        {
            return std::unexpected(NumberLiteralError::OutOfRange);
        }
        if (result.ec != std::errc{} || result.ptr != end)
        {
            return std::unexpected(NumberLiteralError::Invalid);
        }

        // Non-decimal literals use the entire bit width of their declared type.
        const auto bits = negative ? std::uint64_t{0} - magnitude : magnitude;
        return wide ? std::bit_cast<std::int64_t>(bits)
            : std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(bits));
    }

    bool int64IsLong(javac::jlong val, std::u16string_view spelling)
    {
        if (!spelling.empty())
        {
            return hasLongSuffix(spelling);
        }
        return val < std::numeric_limits<std::int32_t>::min()
            || val > std::numeric_limits<std::int32_t>::max();
    }

    template<typename Float>
    static std::expected<Float, NumberLiteralError> floatingFromString(std::u16string_view str)
    {
        const bool negative = str.starts_with(u'-');
        if (negative || str.starts_with(u'+'))
        {
            str.remove_prefix(1);
        }

        const bool decimalInteger = !str.empty() && std::ranges::all_of(str, [](char16_t ch)
        {
            return ch >= u'0' && ch <= u'9';
        });
        if (!decimalInteger && !isFloat(str))
        {
            return std::unexpected(NumberLiteralError::Invalid);
        }

        if (str.ends_with(u'f') || str.ends_with(u'F') || str.ends_with(u'd') || str.ends_with(u'D'))
        {
            str.remove_suffix(1);
        }

#ifdef __APPLE__
        // Apple libc++ may lack floating-point from_chars. Parse with the C locale.
        struct NumericLocale
        {
            locale_t value = newlocale(LC_NUMERIC_MASK, "C", nullptr);

            ~NumericLocale()
            {
                if (value)
                {
                    freelocale(value);
                }
            }
        };
        static const NumericLocale locale;
        if (!locale.value)
        {
            return std::unexpected(NumberLiteralError::Invalid);
        }

        const auto number = normalizeNumber(str);
        char* end = nullptr;
        errno = 0;
        Float value;
        if constexpr (std::is_same_v<Float, float>)
        {
            value = strtof_l(number.c_str(), &end, locale.value);
        }
        else
        {
            value = strtod_l(number.c_str(), &end, locale.value);
        }
        if (end != number.data() + number.size())
        {
            return std::unexpected(NumberLiteralError::Invalid);
        }
        if (!std::isfinite(value) || (errno == ERANGE && value == 0))
        {
            return std::unexpected(NumberLiteralError::OutOfRange);
        }
#else
        const bool hex = str.starts_with(u"0x") || str.starts_with(u"0X");
        if (hex)
        {
            str.remove_prefix(2);
        }
        const auto number = normalizeNumber(str);
        Float value;
        const auto end = number.data() + number.size();
        const auto result = std::from_chars(number.data(), end, value,
            hex ? std::chars_format::hex : std::chars_format::general);
        if (result.ec == std::errc::result_out_of_range)
        {
            return std::unexpected(NumberLiteralError::OutOfRange);
        }
        if (result.ec != std::errc{} || result.ptr != end)
        {
            return std::unexpected(NumberLiteralError::Invalid);
        }
#endif
        return negative ? -value : value;
    }

    std::expected<javac::jfloat, NumberLiteralError> floatFromString(std::u16string_view str)
    {
        return floatingFromString<javac::jfloat>(str);
    }

    std::expected<javac::jdouble, NumberLiteralError> doubleFromString(std::u16string_view str)
    {
        return floatingFromString<javac::jdouble>(str);
    }

    bool is32Float(std::u16string_view str)
    {
        return (str.ends_with(u'f') || str.ends_with(u'F')) && isFloat(str);
    }

    javac::jboolean boolFromString(std::u16string_view input)
    {
        return input == u"true";
    }

    bool isActualClass(const javac::ast::TypeNode& typeNode)
    {
        return typeNode.objectType == javac::ast::ObjectType::Class
            || typeNode.objectType == javac::ast::ObjectType::GenericClass;
    }

    bool isPrimitive(const javac::ast::TypeNode& typeNode)
    {
        return typeNode.objectType == javac::ast::ObjectType::Primitive;
    }

    bool canExtImplTo(const javac::ast::TypeNode& typeNode)
    {
        return isActualClass(typeNode);
    }

    bool canPermit(const javac::ast::TypeNode& typeNode)
    {
        return typeNode.objectType == javac::ast::ObjectType::Class
            && std::ranges::none_of(typeNode.nameParts, [](const javac::ast::TypeNamePart& part)
            {
                return !part.annotations.empty();
            });
    }

    bool canGeneric(const javac::ast::TypeNode& typeNode)
    {
        return isActualClass(typeNode) || typeNode.objectType == javac::ast::ObjectType::Array;
    }

    bool haveModifier(const std::vector<javac::ast::ModifierFlag>& modifiers, javac::FlagType flag)
    {
        return std::ranges::any_of(modifiers, [flag](const auto& modifier)
        {
            return modifier.flagType == flag;
        });
    }

    const javac::ast::ModifierFlag* findInvalidMethodModifier(const std::vector<javac::ast::ModifierFlag>& modifiers,
        MethodDeclContext context, javac::LangLevel langLevel)
    {
        using enum javac::FlagType;
        static constexpr javac::FlagType normal[] = {
            Public, Protected, Private, Abstract, Static, Final, Native, Synchronized, Strictfp
        };

        const auto invalid = std::ranges::find_if_not(modifiers, [&](const auto& modifier)
        {
            if (!modifier.flagType)
            {
                return true;
            }
            const auto flag = *modifier.flagType;
            switch (context)
            {
            case MethodDeclContext::Normal:
            case MethodDeclContext::WithinAbstractClass:
                return contains(normal, flag);
            case MethodDeclContext::WithinInterface:
                return flag == Public || flag == Abstract || flag == Default || flag == Static || flag == Strictfp
                    || (flag == Private && langLevel >= javac::LangLevel::Nine);
            case MethodDeclContext::WithinAnnotation:
                return flag == Public || flag == Abstract;
            }
            return false;
        });
        return invalid == modifiers.end() ? nullptr : &*invalid;
    }

    const javac::ast::ModifierFlag* findInvalidClassModifier(const std::vector<javac::ast::ModifierFlag>& modifiers, javac::LangLevel langLevel,
        ClassDeclContext context)
    {
        using enum javac::FlagType;
        const auto invalid = std::ranges::find_if_not(modifiers, [&](const auto& modifier)
        {
            if (!modifier.flagType)
            {
                return true;
            }
            switch (*modifier.flagType)
            {
            case Abstract:
            case Final:
            case Strictfp:
                return true;
            case Public:
                return context != ClassDeclContext::Local;
            case Protected:
            case Private:
                return context == ClassDeclContext::Member;
            case Static:
                return context != ClassDeclContext::TopLevel && context != ClassDeclContext::Local;
            case Sealed:
            case NonSealed:
                return context != ClassDeclContext::Local && langLevel >= javac::LangLevel::Seventeen;
            default:
                return false;
            }
        });
        return invalid == modifiers.end() ? nullptr : &*invalid;
    }

    const javac::ast::ModifierFlag* findInvalidFieldModifier(const std::vector<javac::ast::ModifierFlag>& modifiers, ClassDeclContext context)
    {
        static constexpr javac::FlagType allowed[] = {
            javac::FlagType::Public,
            javac::FlagType::Protected,
            javac::FlagType::Private,
            javac::FlagType::Static,
            javac::FlagType::Final,
            javac::FlagType::Transient,
            javac::FlagType::Volatile
        };
        const auto invalid = std::ranges::find_if_not(modifiers, [&](const auto& modifier)
        {
            if (!modifier.flagType.has_value())
            {
                return true;
            }
            const auto flag = *modifier.flagType;
            if (isInterfaceBody(context))
            {
                return flag == javac::FlagType::Public || flag == javac::FlagType::Static || flag == javac::FlagType::Final;
            }
            return contains(allowed, flag);
        });
        return invalid == modifiers.end() ? nullptr : &*invalid;
    }

    const javac::ast::ModifierFlag* findInvalidConstructorModifier(const std::vector<javac::ast::ModifierFlag>& modifiers)
    {
        static constexpr javac::FlagType allowed[] = {
            javac::FlagType::Public,
            javac::FlagType::Protected,
            javac::FlagType::Private,
        };
        const auto invalid = std::ranges::find_if_not(modifiers, [&](const auto& modifier)
        {
            if (!modifier.flagType.has_value())
            {
                return true;
            }
            return contains(allowed, modifier.flagType.value());
        });
        return invalid == modifiers.end() ? nullptr : &*invalid;
    }

    std::optional<ModifierConflict> findModifierConflict(
        const std::vector<javac::ast::ModifierFlag>& modifiers, ModifierDeclaration declaration)
    {
        using enum javac::FlagType;
        using javac::FlagType;
        using javac::ast::ParserExceptionType;

        const auto isAccess = [](FlagType flag)
        {
            return flag == Public || flag == Protected || flag == Private;
        };
        const auto isSealing = [](FlagType flag)
        {
            return flag == Sealed || flag == NonSealed || flag == Final;
        };
        const auto conflictsWithAbstractMethod = [](FlagType flag)
        {
            return flag == Private || flag == Static || flag == Final || flag == Synchronized
                || flag == Native || flag == Strictfp || flag == Default;
        };
        const auto conflictsWithDefaultMethod = [](FlagType flag)
        {
            return flag == Static || flag == Private;
        };

        std::optional<ModifierConflict> accessConflict;
        std::optional<ModifierConflict> specificConflict;
        for (auto current = modifiers.begin(); current != modifiers.end(); ++current)
        {
            if (!current->flagType)
            {
                continue;
            }
            const auto flag = *current->flagType;
            for (auto previous = modifiers.begin(); previous != current; ++previous)
            {
                if (!previous->flagType)
                {
                    continue;
                }
                const auto other = *previous->flagType;
                const auto pair = [flag, other](FlagType first, FlagType second)
                {
                    return (flag == first && other == second) || (flag == second && other == first);
                };
                if (flag == other)
                {
                    return ModifierConflict{javac::ast::ParserExceptionType::DuplicateModifier,
                        current->range, previous->range};
                }
                if (!accessConflict && isAccess(flag) && isAccess(other))
                {
                    accessConflict = ModifierConflict{javac::ast::ParserExceptionType::ConflictingAccessModifiers, current->range, previous->range};
                }
                if (!specificConflict)
                {
                    if (declaration == ModifierDeclaration::Class
                        && (pair(Abstract, Final) || (isSealing(flag) && isSealing(other))))
                    {
                        specificConflict = ModifierConflict{javac::ast::ParserExceptionType::ConflictingClassModifiers, current->range, previous->range};
                    }
                    if (declaration == ModifierDeclaration::Field && pair(Final, Volatile))
                    {
                        specificConflict = ModifierConflict{javac::ast::ParserExceptionType::ConflictingFieldModifiers, current->range, previous->range};
                    }
                    if (declaration == ModifierDeclaration::Method
                        && ((flag == Abstract && conflictsWithAbstractMethod(other))
                            || (other == Abstract && conflictsWithAbstractMethod(flag))
                            || pair(Native, Strictfp)
                            || (flag == Default && conflictsWithDefaultMethod(other))
                            || (other == Default && conflictsWithDefaultMethod(flag))))
                    {
                        specificConflict = ModifierConflict{javac::ast::ParserExceptionType::ConflictingMethodModifiers, current->range, previous->range};
                    }
                }
            }
        }
        return accessConflict ? accessConflict : specificConflict;
    }
} // jcutils
