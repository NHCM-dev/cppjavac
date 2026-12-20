//
// Created by NHCM on 2026/11/22.
//

#include "JavaDef.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <map>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace javac
{
    jint javaStringHash(ustr_view text)
    {
        uint32_t hash = 0;
        for (char16_t unit : text)
            hash = hash * 31u + static_cast<uint32_t>(unit);
        return std::bit_cast<jint>(hash);
    }

    bool canWidenPrimitive(PrimitiveType source, PrimitiveType target)
    {
        using enum PrimitiveType;
        switch (source)
        {
            case Byte:
                return target == Short || target == Int || target == Long || target == Float || target == Double;
            case Short:
            case Char:
                return target == Int || target == Long || target == Float || target == Double;
            case Int:
                return target == Long || target == Float || target == Double;
            case Long:
                return target == Float || target == Double;
            case Float:
                return target == Double;
            default:
                return false;
        }
    }

    ustr_view boxedPrimitiveName(PrimitiveType type)
    {
        for (const auto& [primitive, name] : primitiveWrappers)
        {
            if (primitive == type)
            {
                return name;
            }
        }
        return {};
    }

    opt<PrimitiveType> unboxedPrimitiveType(ustr_view name)
    {
        for (const auto& [primitive, wrapper] : primitiveWrappers)
        {
            if (wrapper == name)
            {
                return primitive;
            }
        }
        return std::nullopt;
    }

    static jlong floatingToInteger(jdouble value, jlong minimum, jlong maximum)
    {
        // The positive bound is exclusive and exactly representable for both int and long.
        const jdouble lowerBound = static_cast<jdouble>(minimum);
        if (std::isnan(value))
        {
            return 0;
        }
        if (value <= lowerBound)
        {
            return minimum;
        }
        if (value >= -lowerBound)
        {
            return maximum;
        }
        return static_cast<jlong>(value);
    }

    template <typename Target, typename Source>
    static Target castNumericConstant(Source value)
    {
        if constexpr (std::is_floating_point_v<Source> && std::is_integral_v<Target>)
        {
            const jdouble floatingValue = static_cast<jdouble>(value);
            if constexpr (std::is_same_v<Target, jlong>)
            {
                return floatingToInteger(floatingValue, JLONG_MIN, JLONG_MAX);
            }

            // JLS 5.1.3 converts through int before narrowing to byte, short, or char.
            const jint intermediate = static_cast<jint>(floatingToInteger(floatingValue, JINT_MIN, JINT_MAX));
            return static_cast<Target>(intermediate);
        }
        else if constexpr (std::is_same_v<Source, jdouble> && std::is_same_v<Target, jfloat>)
        {
            constexpr jfloat maxFloat = std::numeric_limits<jfloat>::max();
            // Halfway between the largest float and the next value at float precision.
            constexpr jdouble overflowThreshold = 0x1.ffffffp127;
            const jdouble magnitude = std::abs(value);
            if (magnitude >= overflowThreshold)
            {
                return std::signbit(value) ? -std::numeric_limits<jfloat>::infinity()
                                           : std::numeric_limits<jfloat>::infinity();
            }
            if (magnitude > maxFloat)
            {
                return std::signbit(value) ? -maxFloat : maxFloat;
            }
        }
        return static_cast<Target>(value);
    }

    bool isPrimitiveType(const ConstantValue& value, PrimitiveType type)
    {
        switch (type)
        {
            case PrimitiveType::Boolean:
                return std::holds_alternative<jboolean>(value);
            case PrimitiveType::Byte:
                return std::holds_alternative<jbyte>(value);
            case PrimitiveType::Short:
                return std::holds_alternative<jshort>(value);
            case PrimitiveType::Char:
                return std::holds_alternative<jchar>(value);
            case PrimitiveType::Int:
                return std::holds_alternative<jint>(value);
            case PrimitiveType::Long:
                return std::holds_alternative<jlong>(value);
            case PrimitiveType::Float:
                return std::holds_alternative<jfloat>(value);
            case PrimitiveType::Double:
                return std::holds_alternative<jdouble>(value);
        }
        return false;
    }

    opt<ConstantValue> castConstantValue(const ConstantValue& value, PrimitiveType target)
    {
        return std::visit(
            [target](const auto& source) -> opt<ConstantValue>
            {
                using Source = std::remove_cvref_t<decltype(source)>;
                if constexpr (std::is_same_v<Source, jboolean>)
                {
                    if (target == PrimitiveType::Boolean)
                    {
                        return source;
                    }
                }
                else if constexpr (std::is_arithmetic_v<Source>)
                {
                    switch (target)
                    {
                        case PrimitiveType::Byte:
                            return castNumericConstant<jbyte>(source);
                        case PrimitiveType::Short:
                            return castNumericConstant<jshort>(source);
                        case PrimitiveType::Char:
                            return castNumericConstant<jchar>(source);
                        case PrimitiveType::Int:
                            return castNumericConstant<jint>(source);
                        case PrimitiveType::Long:
                            return castNumericConstant<jlong>(source);
                        case PrimitiveType::Float:
                            return castNumericConstant<jfloat>(source);
                        case PrimitiveType::Double:
                            return castNumericConstant<jdouble>(source);
                        case PrimitiveType::Boolean:
                            break;
                    }
                }
                return std::nullopt;
            },
            value);
    }

    opt<ConstantValue> implicitPrimitiveConvert(const ConstantValue& value, PrimitiveType target)
    {
        if (isPrimitiveType(value, target))
        {
            return value;
        }

        using enum PrimitiveType;
        const bool smallIntegral = isPrimitiveType(value, Byte) || isPrimitiveType(value, Short)
                                   || isPrimitiveType(value, Char) || isPrimitiveType(value, Int);

        // JLS 5.2 permits narrowing these integral constants when the value fits.
        if (target == Byte || target == Short || target == Char)
        {
            if (!smallIntegral)
            {
                return std::nullopt;
            }

            const jint number = std::get<jint>(*castConstantValue(value, Int));
            const jint min = target == Byte    ? std::numeric_limits<jbyte>::min()
                             : target == Short ? std::numeric_limits<jshort>::min()
                                               : 0;
            const jint max = target == Byte    ? std::numeric_limits<jbyte>::max()
                             : target == Short ? std::numeric_limits<jshort>::max()
                                               : std::numeric_limits<jchar>::max();
            if (number < min || number > max)
            {
                return std::nullopt;
            }
            return castConstantValue(value, target);
        }

        const bool integral = smallIntegral || isPrimitiveType(value, Long);
        switch (target)
        {
            case Int:
            case Long:
                if (smallIntegral)
                {
                    return castConstantValue(value, target);
                }
                break;
            case Float:
                if (integral)
                {
                    return castConstantValue(value, target);
                }
                break;
            case Double:
                if (integral || isPrimitiveType(value, Float))
                {
                    return castConstantValue(value, target);
                }
                break;
            default:
                break;
        }
        return std::nullopt;
    }

    opt<LangLevel> parseLangLevel(int level)
    {
        for (LangLevel supported : {LangLevel::Eight, LangLevel::Nine})
        {
            if (level == static_cast<int>(supported))
            {
                return supported;
            }
        }
        return std::nullopt;
    }

    namespace
    {
        constexpr std::pair<const JavaKeyword*, PrimitiveType> primitiveKeywords[] = {
            {&BOOLEAN, PrimitiveType::Boolean}, {&BYTE, PrimitiveType::Byte},     {&SHORT, PrimitiveType::Short},
            {&CHAR, PrimitiveType::Char},       {&INT, PrimitiveType::Int},       {&LONG, PrimitiveType::Long},
            {&FLOAT, PrimitiveType::Float},     {&DOUBLE, PrimitiveType::Double},
        };
    }

    opt<PrimitiveType> primitiveTypeFromKeyword(const JavaKeyword& keyword)
    {
        for (const auto& [candidate, type] : primitiveKeywords)
        {
            if (keyword == *candidate)
            {
                return type;
            }
        }
        return std::nullopt;
    }

    const JavaKeyword& keywordFromPrimitiveType(PrimitiveType type)
    {
        for (const auto& [keyword, candidate] : primitiveKeywords)
        {
            if (type == candidate)
            {
                return *keyword;
            }
        }
        throw std::invalid_argument("Unknown primitive type");
    }

    opt<FlagType> flagTypeFromKeyword(const JavaKeyword& keyword)
    {
        static constexpr std::pair<JavaKeyword, FlagType> flags[] = {
            {PUBLIC, FlagType::Public},
            {PROTECTED, FlagType::Protected},
            {PRIVATE, FlagType::Private},
            {ABSTRACT, FlagType::Abstract},
            {STATIC, FlagType::Static},
            {FINAL, FlagType::Final},
            {TRANSIENT, FlagType::Transient},
            {VOLATILE, FlagType::Volatile},
            {SYNCHRONIZED, FlagType::Synchronized},
            {NATIVE, FlagType::Native},
            {STRICTFP, FlagType::Strictfp},
            {DEFAULT, FlagType::Default},
            {SEALED, FlagType::Sealed},
            {NON_SEALED, FlagType::NonSealed},
        };
        for (const auto& [candidate, flag] : flags)
        {
            if (keyword == candidate)
            {
                return flag;
            }
        }
        return std::nullopt;
    }

    static const std::map<std::string_view, JavaKeyword> keywords = [] {
        constexpr JavaKeyword entries[] = {
            ABSTRACT, ASSERT, BOOLEAN, BREAK, BYTE, CASE, CATCH, CHAR, CLASS, CONST,
            CONTINUE, DEFAULT, DO, DOUBLE, ELSE, ENUM, EXTENDS, FINAL, FINALLY, FLOAT,
            FOR, GOTO, IF, IMPLEMENTS, IMPORT, INSTANCEOF, INT, INTERFACE, LONG, NATIVE,
            NEW, PACKAGE, PRIVATE, PROTECTED, PUBLIC, RETURN, SHORT, STATIC, STRICTFP,
            SUPER, SWITCH, SYNCHRONIZED, THIS, THROW, THROWS, TRANSIENT, TRY, VOID,
            VOLATILE, WHILE,
            TRUE_LITERAL, FALSE_LITERAL, NULL_LITERAL,
            UNDERSCORE, MODULE, OPEN, OPENS, REQUIRES, TRANSITIVE, EXPORTS, TO, USES,
            PROVIDES, WITH, VAR,
            YIELD, RECORD, SEALED, PERMITS, NON_SEALED,
            WHEN
        };
        std::map<std::string_view, JavaKeyword> index;
        for (const auto& keyword : entries)
        {
            index.emplace(keyword.getString(), keyword);
        }
        return index;
    }();

    const JavaKeyword* findKeyword(std::string_view spelling)
    {
        const auto it = keywords.find(spelling);
        return it == keywords.end() ? nullptr : &it->second;
    }

    const JavaKeyword* findKeywordUtf16(ustr_view word)
    {
        std::string ascii;
        ascii.reserve(word.size());

        for (char16_t ch : word)
        {
            if (ch > 0x7F)
            {
                return nullptr;
            }
            ascii.push_back(static_cast<char>(ch));
        }

        return findKeyword(ascii);
    }

    template <typename Char>
    static bool hasValidAsciiIdentifierCharacters(std::basic_string_view<Char> name, bool allowNumericStart)
    {
        const auto isDigit = [](Char ch) { return ch >= '0' && ch <= '9'; };
        const auto isLetter = [](Char ch) {
            return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_' || ch == '$';
        };

        return !name.empty()
            && (isLetter(name.front()) || (allowNumericStart && isDigit(name.front())))
            && std::ranges::all_of(name.substr(1), [&](Char ch) { return isLetter(ch) || isDigit(ch); });
    }

    bool hasValidIdentifierCharacters(std::string_view name, bool allowNumericStart)
    {
        return hasValidAsciiIdentifierCharacters(name, allowNumericStart);
    }

    enum class IdentifierCharacter
    {
        Invalid,
        Start,
        Part,
        Digit
    };

    struct IdentifierRange
    {
        char32_t first;
        char32_t last;
        IdentifierCharacter kind;
    };

    static IdentifierCharacter getIdentifierCharacter(char32_t codePoint)
    {
        static constexpr IdentifierRange ranges[] = {
#include "JavaIdentifierRanges.inc"
        };
        const auto* range = std::ranges::lower_bound(ranges, codePoint, {}, &IdentifierRange::last);
        if (range != std::end(ranges) && range->first <= codePoint)
        {
            return range->kind;
        }
        return IdentifierCharacter::Invalid;
    }

    std::size_t getJavaIdentifierLength(ustr_view source, bool allowNumericStart)
    {
        std::size_t length = 0;
        while (length < source.size())
        {
            char32_t codePoint = source[length];
            std::size_t width = 1;
            if (codePoint >= 0xD800 && codePoint <= 0xDBFF && length + 1 < source.size())
            {
                const char32_t low = source[length + 1];
                if (low >= 0xDC00 && low <= 0xDFFF)
                {
                    codePoint = 0x10000 + ((codePoint - 0xD800) << 10) + (low - 0xDC00);
                    width = 2;
                }
            }

            const auto kind = getIdentifierCharacter(codePoint);
            if (kind == IdentifierCharacter::Invalid
                || (length == 0 && kind != IdentifierCharacter::Start
                    && !(allowNumericStart && kind == IdentifierCharacter::Digit)))
            {
                break;
            }
            length += width;
        }
        return length;
    }

    bool hasValidIdentifierCharacters(ustr_view name, bool allowNumericStart)
    {
        return !name.empty() && getJavaIdentifierLength(name, allowNumericStart) == name.size();
    }

    template <typename Char>
    static bool isValidUnqualifiedName(std::basic_string_view<Char> name)
    {
        if (name.empty())
        {
            return false;
        }
        return std::ranges::none_of(name, [](Char ch) {
            return ch == '.' || ch == ';' || ch == '[' || ch == '/';
        });
        return true;
    }

    template <typename Char>
    static bool isValidInternalClassName(std::basic_string_view<Char> name)
    {
        while (true)
        {
            const auto separator = name.find(static_cast<Char>('/'));
            if (!isValidUnqualifiedName(name.substr(0, separator)))
            {
                return false;
            }
            if (separator == name.npos)
            {
                return true;
            }
            name.remove_prefix(separator + 1);
        }
    }

    template <typename Char>
    static bool isValidOrdinaryMethodName(std::basic_string_view<Char> name)
    {
        return isValidUnqualifiedName(name)
            && name.find(static_cast<Char>('<')) == name.npos
            && name.find(static_cast<Char>('>')) == name.npos;
    }

    bool isValidJvmInternalClassName(std::string_view name)
    {
        return isValidInternalClassName(name);
    }

    bool isValidJvmInternalClassName(ustr_view name)
    {
        return isValidInternalClassName(name);
    }

    bool isValidJvmFieldName(std::string_view name)
    {
        return isValidUnqualifiedName(name);
    }

    bool isValidJvmFieldName(ustr_view name)
    {
        return isValidUnqualifiedName(name);
    }

    bool isValidJvmOrdinaryMethodName(std::string_view name)
    {
        return isValidOrdinaryMethodName(name);
    }

    bool isValidJvmOrdinaryMethodName(ustr_view name)
    {
        return isValidOrdinaryMethodName(name);
    }
} // namespace javac
