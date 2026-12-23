//
// Created by NHCM on 2026/11/25.
//

#ifndef CPPJAVAC_PARSERUTIL_H
#define CPPJAVAC_PARSERUTIL_H
#include <expected>
#include <string_view>

#include "ParserException.h"
#include "../astdefs/ASTDef.h"
#include "main/core/def/JavaDef.h"

#ifdef __APPLE__
#include <xlocale.h>
#endif

namespace jcutils
{
#ifdef __APPLE__
    namespace parser_detail
    {
        struct NumericLocale
        {
            locale_t value;

            NumericLocale();
            ~NumericLocale();
        };
    }
#endif

    enum class NumberLiteralError
    {
        Invalid,
        OutOfRange
    };

    /**
     * Parse a Java integer literal and return its signed value.
     * @param str UTF-16 integer with an optional sign and l/L suffix
     * @return parsed int64_t result
     */
    std::expected<javac::jlong, NumberLiteralError> int64FromString(ustr_view str);
    // Check the l/L suffix when a spelling is provided, otherwise check the int32_t range.
    bool int64IsLong(javac::jlong val, ustr_view spelling = {});

    /**
     * Parse a decimal or hexadecimal floating-point number as a double.
     * @param str UTF-16 number with an optional sign and Java floating-point suffix
     * @return parsed double value
     */
    std::expected<javac::jdouble, NumberLiteralError> doubleFromString(ustr_view str);

    // Parse at float precision with the same syntax and errors as doubleFromString.
    std::expected<javac::jfloat, NumberLiteralError> floatFromString(ustr_view str);

    // Return true if the spelling is a Java floating-point literal with an f/F suffix.
    bool is32Float(ustr_view str);

    javac::jboolean boolFromString(ustr_view input);

    bool isActualClass(const javac::ast::TypeNode& typeNode);
    bool isPrimitive(const javac::ast::TypeNode& typeNode);

    // Check the written type form for extends, implements or a declared type parameter bound.
    bool canExtImplTo(const javac::ast::TypeNode& typeNode);
    // Check the type name in a permits clause.
    bool canPermit(const javac::ast::TypeNode& typeNode);
    // Check a type argument or wildcard bound. Allow primitives only for exact arguments.
    bool canGeneric(const javac::ast::TypeNode& typeNode);


    bool haveModifier(const std::vector<javac::ast::ModifierFlag>& modifiers, javac::FlagType flag);

    enum class ClassDeclContext
    {
        TopLevel,
        Member,
        StaticMember,
        Anonymous,
        WithinInterface, // Member class declared in an interface.
        WithinAnnotation, // Member class declared in an annotation interface.
        Local,
        WithinEnum,
        WithinRecord,
        Compact
    };

    [[nodiscard]] constexpr bool isInterfaceBody(ClassDeclContext context)
    {
        return context == ClassDeclContext::WithinInterface || context == ClassDeclContext::WithinAnnotation;
    }

    enum class MethodDeclContext
    {
        Normal,
        WithinAbstractClass,
        WithinInterface, // method i
        WithinAnnotation
    };

    const javac::ast::ModifierFlag* findInvalidClassModifier(const std::vector<javac::ast::ModifierFlag>& modifiers,
        javac::LangLevel langLevel = javac::LangLevel::Eight,
        ClassDeclContext context = ClassDeclContext::TopLevel);
    const javac::ast::ModifierFlag* findInvalidFieldModifier(const std::vector<javac::ast::ModifierFlag>& modifiers,
        ClassDeclContext context = ClassDeclContext::TopLevel);
    const javac::ast::ModifierFlag* findInvalidMethodModifier(const std::vector<javac::ast::ModifierFlag>& modifiers,
        MethodDeclContext context = MethodDeclContext::Normal,
        javac::LangLevel langLevel = javac::LangLevel::Eight);
    const javac::ast::ModifierFlag* findInvalidConstructorModifier(const std::vector<javac::ast::ModifierFlag>& modifiers);

    enum class ModifierDeclaration
    {
        Class,
        Field,
        Method,
        Constructor
    };

    struct ModifierConflict
    {
        javac::ast::ParserExceptionType type;
        opt<SourceRange> range;
        opt<SourceRange> relatedRange;
    };

    // Duplicate errors take priority over access conflicts and declaration-specific conflicts.
    [[nodiscard]] opt<ModifierConflict> findModifierConflict(
        const std::vector<javac::ast::ModifierFlag>& modifiers, ModifierDeclaration declaration);

    enum class StatementContext
    {
        Embedded,
        Block
    };

    enum class VariableDeclContext
    {
        Local,
        EnhancedFor,
        TryResource
    };

} // jcutils

#endif //CPPJAVAC_PARSERUTIL_H
