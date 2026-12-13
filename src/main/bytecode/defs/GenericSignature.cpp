#include "GenericSignature.h"

namespace javac::bc
{
    [[nodiscard]] bool SignatureReader::empty() const
    {
        return input.empty();
    }

    [[nodiscard]] char16_t SignatureReader::peek() const
    {
        return empty() ? u'\0' : input.front();
    }

    bool SignatureReader::take(char16_t ch)
    {
        if (empty() || peek() != ch)
        {
            return false;
        }
        input.remove_prefix(1);
        return true;
    }

    ustr SignatureReader::name(ustr_view delimiters)
    {
        const std::size_t end = input.find_first_of(delimiters);
        if (end == ustr_view::npos || end == 0)
        {
            return {};
        }
        ustr value(input.substr(0, end));
        input.remove_prefix(end);
        return value;
    }

    opt<SignatureType> SignatureReader::type(std::size_t depth)
    {
        if (empty() || depth > 128)
        {
            return std::nullopt;
        }
        SignatureType value{.tag = peek()};
        input.remove_prefix(1);
        if (value.tag == u'T')
        {
            value.name = name(u";");
            if (!value.name.empty() && take(u';'))
            {
                return value;
            }
            return std::nullopt;
        }
        if (value.tag == u'L')
        {
            value.name = name(u"<.;");
            if (value.name.empty())
            {
                return std::nullopt;
            }
            while (true)
            {
                if (take(u'<'))
                {
                    while (!take(u'>'))
                    {
                        opt<SignatureType> argument = type(depth + 1);
                        if (!argument || argument->tag == u'V')
                        {
                            return std::nullopt;
                        }
                        value.arguments.push_back(smove(*argument));
                    }
                }
                if (!take(u'.'))
                {
                    if (take(u';'))
                    {
                        return value;
                    }
                    return std::nullopt;
                }
                ustr suffix = name(u"<.;");
                if (suffix.empty())
                {
                    return std::nullopt;
                }
                ustr nested = value.name + u'$' + suffix;
                value = SignatureType{
                    .tag = u'L',
                    .name = smove(nested),
                    .enclosing = makeUniq<SignatureType>(smove(value))
                };
            }
        }
        if (value.tag == u'[' || value.tag == u'+' || value.tag == u'-')
        {
            opt<SignatureType> element = type(depth + 1);
            if (!element || element->tag == u'V')
            {
                return std::nullopt;
            }
            value.arguments.push_back(smove(*element));
        } else if (value.tag != u'*' && value.tag != u'V' && !parseFieldDescriptor(ustr_view(&value.tag, 1)))
        {
            return std::nullopt;
        }
        return value;
    }

    bool SignatureReader::parameters(std::vector<SignatureParameter>& result)
    {
        if (!take(u'<'))
        {
            return true;
        }
        while (!take(u'>'))
        {
            SignatureParameter parameter{.name = name(u":")};
            if (parameter.name.empty() || !take(u':'))
            {
                return false;
            }
            if (peek() != u':' && peek() != u'>')
            {
                opt<SignatureType> bound = type();
                if (!bound)
                {
                    return false;
                }
                parameter.bounds.push_back(smove(*bound));
            }
            while (take(u':'))
            {
                opt<SignatureType> bound = type();
                if (!bound)
                {
                    return false;
                }
                parameter.bounds.push_back(smove(*bound));
            }
            result.push_back(smove(parameter));
        }
        return true;
    }

    opt<GenericSignature> parseClassSignature(ustr_view text)
    {
        SignatureReader reader(text);
        GenericSignature signature;
        if (!reader.parameters(signature.parameters))
        {
            return std::nullopt;
        }
        while (!reader.empty())
        {
            opt<SignatureType> type = reader.type();
            if (!type || type->tag != u'L')
            {
                return std::nullopt;
            }
            signature.types.push_back(smove(*type));
        }
        if (signature.types.empty())
        {
            return std::nullopt;
        }
        return signature;
    }

    opt<GenericSignature> parseMethodSignature(ustr_view text)
    {
        SignatureReader reader(text);
        GenericSignature signature;
        if (!reader.parameters(signature.parameters) || !reader.take(u'('))
        {
            return std::nullopt;
        }
        while (!reader.take(u')'))
        {
            opt<SignatureType> parameter = reader.type();
            if (!parameter || parameter->tag == u'V')
            {
                return std::nullopt;
            }
            signature.types.push_back(smove(*parameter));
        }
        signature.returnType = reader.type();
        if (!signature.returnType)
        {
            return std::nullopt;
        }
        while (reader.take(u'^'))
        {
            opt<SignatureType> type = reader.type();
            if (!type || (type->tag != u'L' && type->tag != u'T'))
            {
                return std::nullopt;
            }
            signature.thrownTypes.push_back(smove(*type));
        }
        if (!reader.empty())
        {
            return std::nullopt;
        }
        return signature;
    }

    opt<SignatureType> parseFieldSignature(ustr_view text)
    {
        SignatureReader reader(text);
        opt<SignatureType> type = reader.type();
        if (!type || !reader.empty() || (type->tag != u'L' && type->tag != u'T' && type->tag != u'['))
        {
            return std::nullopt;
        }
        return type;
    }
} // namespace javac::bc
