//
// Created by NHCM on 2026/11/25.
//

#ifndef CPPJAVAC_PARSEREXCEPTION_H
#define CPPJAVAC_PARSEREXCEPTION_H

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "main/lexer/LexerDef.h"

namespace javac::ast
{
    enum class ParserExceptionType : std::uint8_t
    {
        EXTENSION_VoidInGeneric,

        GotoIsReserved,

        ExpectSymbol,
        ExpectKeyword,
        ExpectIdentifier,
        ExpectClassLiteral,
        ExpectColon,
        ExpectColonOrArrow,
        ExpectVarDeclarationOrVarReference,
        ExpectThrowableType,
        ExpectLParenAfterFor,
        ExpectRParenOrSemicolon,
        ExpectAssign,
        ExpectInitializerForInferredVar,
        ExpectCatchOrFinally,
        ExpectStatementExpression,
        ExpectTypeSpecification,
        ExpectShiftSymbol,
        ExpectBitwiseSymbol,
        ExpectLogicalSymbol,
        ExpectIncDecSymbol,
        InvalidAssignmentTarget,

        MultipleExtends,
        MultipleImplements,
        MultiplePermits,
        MultipleVarDeclarations,

        NeedBraceForClassDeclaration,

        NotLiteral,
        
        OutOfRangeNumberLiteral,

        KeywordInTypeSpecification,
        KeywordInParameterTypeSpecification,
        KeywordInClassLiteral,

        VoidAsTypeSpecification,

        DuplicateFinalInParameterTypeSpecification,
        DuplicateModifier,

        TypeArgUnboundUndefinedBehaviour,

        AnnotationInArrayDimension,

        CannotExtendsTo,
        CannotBeSuper,
        CannotImplementsTo,
        CannotPermitsTo,

        GenericInClassLiteral,
        ArrayDimensionInTryResource,
        ArrayDimensionInInferredVar,
        ArrayInitializerInInferredVar,

        ModifierNotAllowedForClass,
        ModifierNotAllowedForField,
        ModifierNotAllowedForMethod,
        ModifierNotAllowedForConstructor,
        ModifierNotAllowedForCatchParameter,
        ModifierNotAllowedForLocalVariable,

        ConflictingAccessModifiers,
        ConflictingClassModifiers,
        ConflictingFieldModifiers,
        ConflictingMethodModifiers,

        TypeParametersNotAllowedForAnnotationElement,
        TypeParametersNotAllowedForField,

        InvalidNumberLiteral,
        InvalidExactGeneric,
        InvalidClassInstanceCreationType,
        InvalidArrayCreationType,
        InvalidInstanceOfType,
        InvalidMethodReference,
        InvalidPattern,
        SizedDimensionAfterUnsizedDimension,
        ArrayInitializerWithSizedDimension,
        ExpectArrayInitializer,
        InvalidThrowsType,
        InvalidAnnotationElementType,
        InvalidClassMember,
        InvalidSwitchLabel,
        InvalidInferredVariableDeclaration,
        InvalidConstantExpression,
        InvalidConstructorInvocation,
        InvalidModuleDirective,
        InvalidTypeDeclaration,

        UnsupportedParameterDefault,
        UnsupportedMemberTypeDeclaration,
        UnsupportedFieldInitializer,
        UnsupportedStatement,
        UnsupportedExpression,
        UnsupportedElementExpression,

        ConstructorNotAllowedInContext,

        ReceiverParameterNotAllowed,

        AbstractMethodInNonAbstractClass,

        InterfaceFieldRequiresInitializer,

        ConstructorNameMismatch,
        ConstructorInAnonymousClass,
        StaticMemberInAnonymousClassBeforeJava16,

        StaticInitializerInMemberClass,

        ArrowColonMixUseInSwitch,

        InitializerNotAllowedForEnhancedFor,

        InstanceMemberNotAllowedInRecord,
        InvalidTokenStream,
        MisplacedImport,
        VarargsMustBeLast,
    };

    namespace ParserErrorFormat
    {
        inline constexpr std::string_view EXTENSION_VoidInGeneric = "Void is allowed as a type argument only with the extension enabled";
        inline constexpr std::string_view GotoIsReserved = "'goto' is reserved";
        inline constexpr std::string_view ExpectSymbol = "Expected '%s', found %t";
        inline constexpr std::string_view ExpectKeyword = "Expected keyword '%s', found %t";
        inline constexpr std::string_view ExpectIdentifier = "Expected an identifier, found %t";
        inline constexpr std::string_view ExpectClassLiteral = "Expected a class literal";
        inline constexpr std::string_view ExpectColon = "Expected ':' after the switch label";
        inline constexpr std::string_view ExpectColonOrArrow = "Expected ':' or '->' after the switch label";
        inline constexpr std::string_view ExpectVarDeclarationOrVarReference = "Expected a variable declaration or reference as a try resource";
        inline constexpr std::string_view ExpectThrowableType = "Expected an exception type in the catch parameter";
        inline constexpr std::string_view ExpectLParenAfterFor = "Expected '(' after 'for'";
        inline constexpr std::string_view ExpectRParenOrSemicolon = "Expected ')' or ';' after the try resource";
        inline constexpr std::string_view ExpectAssign = "Expected '=' and an initializer for the try resource";
        inline constexpr std::string_view ExpectInitializerForInferredVar = "An inferred variable requires an initializer";
        inline constexpr std::string_view ExpectCatchOrFinally = "Expected 'catch' or 'finally' after the try block";
        inline constexpr std::string_view ExpectStatementExpression = "Expected an assignment, increment, decrement, method call, or object creation";
        inline constexpr std::string_view ExpectTypeSpecification = "Expected a type";
        inline constexpr std::string_view ExpectShiftSymbol = "Expected a shift operator";
        inline constexpr std::string_view ExpectBitwiseSymbol = "Expected a bitwise operator";
        inline constexpr std::string_view ExpectLogicalSymbol = "Expected a logical operator";
        inline constexpr std::string_view ExpectIncDecSymbol = "Expected '++' or '--'";
        inline constexpr std::string_view InvalidAssignmentTarget = "Invalid assignment target";
        inline constexpr std::string_view MultipleExtends = "Only one 'extends' clause is allowed";
        inline constexpr std::string_view MultipleImplements = "Only one 'implements' clause is allowed";
        inline constexpr std::string_view MultiplePermits = "Only one 'permits' clause is allowed";
        inline constexpr std::string_view MultipleVarDeclarations = "Only one variable may be declared here";
        inline constexpr std::string_view NeedBraceForClassDeclaration = "Expected '{' to open the class body";
        inline constexpr std::string_view NotLiteral = "Expected an expression, found %t";
        inline constexpr std::string_view OutOfRangeNumberLiteral = "Numeric literal %t is out of range";
        inline constexpr std::string_view KeywordInTypeSpecification = "Keyword %t cannot be used as a type";
        inline constexpr std::string_view KeywordInParameterTypeSpecification = "This keyword cannot be used as a parameter type";
        inline constexpr std::string_view KeywordInClassLiteral = "Keyword %t cannot be used in a class literal";
        inline constexpr std::string_view VoidAsTypeSpecification = "'void' is not allowed as a type here";
        inline constexpr std::string_view DuplicateFinalInParameterTypeSpecification = "Duplicate 'final' modifier on the parameter";
        inline constexpr std::string_view DuplicateModifier = "Duplicate modifier";
        inline constexpr std::string_view TypeArgUnboundUndefinedBehaviour = "Invalid unbounded type argument";
        inline constexpr std::string_view AnnotationInArrayDimension = "An annotation is not allowed on this array dimension";
        inline constexpr std::string_view CannotExtendsTo = "Invalid type in the 'extends' clause";
        inline constexpr std::string_view CannotBeSuper = "Invalid wildcard bound after 'super'";
        inline constexpr std::string_view CannotImplementsTo = "Invalid type in the 'implements' clause";
        inline constexpr std::string_view CannotPermitsTo = "Invalid type in the 'permits' clause";
        inline constexpr std::string_view GenericInClassLiteral = "Type arguments are not allowed in a class literal";
        inline constexpr std::string_view ArrayDimensionInTryResource = "An array dimension is not allowed after a try resource name";
        inline constexpr std::string_view ArrayDimensionInInferredVar = "An inferred variable cannot declare array dimensions";
        inline constexpr std::string_view ArrayInitializerInInferredVar = "An inferred variable cannot use an array initializer";
        inline constexpr std::string_view ModifierNotAllowedForClass = "Modifier is not allowed on this type declaration";
        inline constexpr std::string_view ModifierNotAllowedForField = "Modifier is not allowed on this field";
        inline constexpr std::string_view ModifierNotAllowedForMethod = "Modifier is not allowed on this method";
        inline constexpr std::string_view ModifierNotAllowedForConstructor = "Modifier is not allowed on this constructor";
        inline constexpr std::string_view ModifierNotAllowedForCatchParameter = "Modifier is not allowed on this catch parameter";
        inline constexpr std::string_view ModifierNotAllowedForLocalVariable = "Modifier is not allowed on this local variable";
        inline constexpr std::string_view ConflictingAccessModifiers = "Conflicting access modifiers";
        inline constexpr std::string_view ConflictingClassModifiers = "Conflicting class modifiers";
        inline constexpr std::string_view ConflictingFieldModifiers = "Conflicting field modifiers";
        inline constexpr std::string_view ConflictingMethodModifiers = "Conflicting method modifiers";
        inline constexpr std::string_view TypeParametersNotAllowedForAnnotationElement = "An annotation element cannot declare type parameters";
        inline constexpr std::string_view TypeParametersNotAllowedForField = "A field cannot declare type parameters";
        inline constexpr std::string_view InvalidNumberLiteral = "Invalid numeric literal %t";
        inline constexpr std::string_view InvalidExactGeneric = "Expected a reference type as the type argument";
        inline constexpr std::string_view InvalidClassInstanceCreationType = "Invalid type for class instance creation";
        inline constexpr std::string_view InvalidArrayCreationType = "Invalid array element type";
        inline constexpr std::string_view InvalidInstanceOfType = "Invalid type after 'instanceof'";
        inline constexpr std::string_view InvalidMethodReference = "Invalid method reference";
        inline constexpr std::string_view InvalidPattern = "Invalid pattern";
        inline constexpr std::string_view SizedDimensionAfterUnsizedDimension = "A sized dimension cannot follow an unsized dimension";
        inline constexpr std::string_view ArrayInitializerWithSizedDimension = "An array with a sized dimension cannot have an initializer";
        inline constexpr std::string_view ExpectArrayInitializer = "Expected an array initializer";
        inline constexpr std::string_view InvalidThrowsType = "Invalid type in the 'throws' clause";
        inline constexpr std::string_view InvalidAnnotationElementType = "Invalid annotation element type";
        inline constexpr std::string_view InvalidClassMember = "Invalid class member declaration";
        inline constexpr std::string_view InvalidSwitchLabel = "Invalid switch label";
        inline constexpr std::string_view InvalidInferredVariableDeclaration = "Lambda parameters must use a consistent type declaration";
        inline constexpr std::string_view InvalidConstantExpression = "Expected a constant expression";
        inline constexpr std::string_view InvalidConstructorInvocation = "Invalid explicit constructor invocation";
        inline constexpr std::string_view InvalidModuleDirective = "Expected a module directive";
        inline constexpr std::string_view InvalidTypeDeclaration = "Expected a type declaration";
        inline constexpr std::string_view UnsupportedParameterDefault = "A parameter default value is not allowed here";
        inline constexpr std::string_view UnsupportedMemberTypeDeclaration = "This member type declaration is not supported";
        inline constexpr std::string_view UnsupportedFieldInitializer = "This field initializer is not supported";
        inline constexpr std::string_view UnsupportedStatement = "This statement is not supported";
        inline constexpr std::string_view UnsupportedExpression = "Invalid expression";
        inline constexpr std::string_view UnsupportedElementExpression = "Invalid annotation element expression";
        inline constexpr std::string_view ConstructorNotAllowedInContext = "A constructor is not allowed here";
        inline constexpr std::string_view ReceiverParameterNotAllowed = "A receiver parameter is not allowed here";
        inline constexpr std::string_view AbstractMethodInNonAbstractClass = "An abstract method requires an abstract class";
        inline constexpr std::string_view InterfaceFieldRequiresInitializer = "An interface field requires an initializer";
        inline constexpr std::string_view ConstructorNameMismatch = "Constructor %t must match the name of its enclosing class '%s'";
        inline constexpr std::string_view ConstructorInAnonymousClass = "An anonymous class cannot declare a constructor";
        inline constexpr std::string_view StaticMemberInAnonymousClassBeforeJava16 = "This static member requires Java 16 in an anonymous class";
        inline constexpr std::string_view StaticInitializerInMemberClass = "A static initializer is not allowed in this class";
        inline constexpr std::string_view ArrowColonMixUseInSwitch = "Cannot mix ':' and '->' in the same switch";
        inline constexpr std::string_view InitializerNotAllowedForEnhancedFor = "An enhanced-for variable cannot have an initializer";
        inline constexpr std::string_view InstanceMemberNotAllowedInRecord = "A record cannot declare an instance field or initializer";
        inline constexpr std::string_view InvalidTokenStream = "Token stream contains invalid tokens";
        inline constexpr std::string_view MisplacedImport = "An import declaration must precede type declarations";
        inline constexpr std::string_view VarargsMustBeLast = "A variable-arity parameter must be last";
        inline constexpr std::string_view VarargsRecordComponentMustBeLast = "A variable-arity record component must be last";

        inline constexpr std::string_view EndOfFile = "end of file";
        inline constexpr std::string_view CompactUnitRequiresMethod = "A compact compilation unit requires a method declaration";
        inline constexpr std::string_view ModuleRequiresJava9 = "Module declarations require Java 9";
        inline constexpr std::string_view ExpectEndOfModuleSource = "Expected the end of the module source";
        inline constexpr std::string_view AnnotationElementHasParameters = "An annotation element cannot declare parameters";
        inline constexpr std::string_view ExpectSuperSuffix = "Expected a member access or method reference after 'super'";
        inline constexpr std::string_view ExpectParenthesizedExpression = "Expected an expression inside the parentheses";
        inline constexpr std::string_view InvalidQualifiedThisOrSuper = "Expected a type name before qualified 'this' or 'super'";
        inline constexpr std::string_view LocalInterfaceRequiresJava16 = "Local interfaces require Java 16";
        inline constexpr std::string_view LocalAnnotationDeclaration = "An annotation type cannot be declared in a block";
        inline constexpr std::string_view LocalEnumRequiresJava16 = "Local enums require Java 16";
    }

    struct ParsingError
    {
        ParserExceptionType type;
        std::optional<SourceRange> range; // Primary source span for the diagnostic.
        std::string formatString;
        std::vector<lex::Token> involvedTokens; // Source tokens involved in the error, in source order.
        std::vector<lex::Token> tokenAsArgument;
        std::vector<std::string> stringAsArgument;

        ParsingError(ParserExceptionType type, std::string_view formatString,
            std::optional<SourceRange> range = std::nullopt, std::vector<lex::Token> involvedTokens = {},
            std::vector<lex::Token> tokenAsArgument = {}, std::vector<std::string> stringAsArgument = {});
        ParsingError(ParserExceptionType type, std::string_view formatString, const lex::Token& token,
            std::vector<lex::Token> tokenAsArgument = {}, std::vector<std::string> stringAsArgument = {});

        // %t formats the next token, %s inserts the next string, and %% writes a literal percent sign.
        [[nodiscard]] std::string message() const;
    };
}

#endif //CPPJAVAC_PARSEREXCEPTION_H
