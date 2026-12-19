#ifndef CPPJAVAC_RENDERTEXT_H
#define CPPJAVAC_RENDERTEXT_H

#include "main/tool/EncodingTool.h"

namespace javac::render
{
    inline std::string quoteUtf16(ustr_view text, char quote = '"', bool asciiOnly = false)
    {
        constexpr char16_t hex[] = u"0123456789ABCDEF";
        ustr result(1, static_cast<char16_t>(quote));
        for (std::size_t index = 0; index < text.size(); ++index)
        {
            const char16_t ch = text[index];
            if (ch == static_cast<unsigned char>(quote) || ch == u'\\')
            {
                result += u'\\';
                result += ch;
                continue;
            }

            if (!asciiOnly && ch >= 0xD800 && ch <= 0xDBFF && index + 1 < text.size()
                && text[index + 1] >= 0xDC00 && text[index + 1] <= 0xDFFF)
            {
                result += ch;
                result += text[++index];
                continue;
            }

            switch (ch)
            {
                case u'\n': result += u"\\n"; break;
                case u'\r': result += u"\\r"; break;
                case u'\t': result += u"\\t"; break;
                default:
                    if (ch < u' ' || (ch >= 0x7F && ch <= 0x9F) || (ch >= 0xD800 && ch <= 0xDFFF)
                        || (asciiOnly && ch > u'~'))
                    {
                        result += u"\\u";
                        for (int shift = 12; shift >= 0; shift -= 4)
                        {
                            result += hex[(ch >> shift) & 0xF];
                        }
                    }
                    else
                    {
                        result += ch;
                    }
            }
        }
        result += static_cast<char16_t>(quote);
        return EncodingTool::utf16ToUtf8(result);
    }

    inline std::string quoteAscii(ustr_view text, char quote)
    {
        return quoteUtf16(text, quote, true);
    }

} // javac::render

#endif // CPPJAVAC_RENDERTEXT_H
