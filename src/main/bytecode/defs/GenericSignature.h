#ifndef CPPJAVAC_GENERICSIGNATURE_H
#define CPPJAVAC_GENERICSIGNATURE_H

#include "ClassFileDef.h"

namespace javac::bc
{
    struct SignatureType
    {
        char16_t tag{};
        ustr name;
        std::vector<SignatureType> arguments;
        uptr<SignatureType> enclosing;
    };

    struct SignatureParameter
    {
        ustr name;
        std::vector<SignatureType> bounds;
    };

    struct GenericSignature
    {
        std::vector<SignatureParameter> parameters;
        std::vector<SignatureType> types;
        opt<SignatureType> returnType;
        std::vector<SignatureType> thrownTypes;
    };

    class SignatureReader
    {
        ustr_view input;

      public:
        explicit SignatureReader(ustr_view text) : input(text)
        {
        }

        [[nodiscard]] bool empty() const;
        [[nodiscard]] char16_t peek() const;
        bool take(char16_t ch);
        ustr name(ustr_view delimiters);
        opt<SignatureType> type(std::size_t depth = 0);
        bool parameters(std::vector<SignatureParameter>& result);
    };

    [[nodiscard]] opt<GenericSignature> parseClassSignature(ustr_view text);
    [[nodiscard]] opt<GenericSignature> parseMethodSignature(ustr_view text);
    [[nodiscard]] opt<SignatureType> parseFieldSignature(ustr_view text);
}

#endif
