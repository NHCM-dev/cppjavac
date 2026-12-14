//
// Created by NHCM on 2026/11/29.
//

#ifndef CPPJAVAC_SEMANTICRESULT_H
#define CPPJAVAC_SEMANTICRESULT_H

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <variant>
#include <vector>

#include "ScopeDef.h"
#include "SymbolDef.h"

namespace javac::ast
{
    struct CompilationUnit;
    struct Expr;
    struct ImportDecl;
    struct TypeNode;
}

namespace javac::semantic
{
    struct ImportBinding
    {
        const ast::ImportDecl* declaration = nullptr;
        std::vector<SymbolId> typesByCanonicalName; // On-demand imports name a package, type or module; a static import can name overloads.
    };

    struct SourceUnit
    {
        Path file;
        const ast::CompilationUnit* tree = nullptr;
        SymbolId module = SymbolId::Invalid;
        SymbolId package = SymbolId::Invalid;
        ScopeId scope = ScopeId::Invalid;
        std::vector<ImportBinding> imports;
    };

    struct ExpressionInfo
    {
        TypeId type = TypeId::Invalid;
        TypeId targetType = TypeId::Invalid; // Contextual target for an expression such as a lambda.
        opt<ConstantValue> constantValue;
    };

    struct ArrayConstructorTarget
    {
        TypeId arrayType = TypeId::Invalid; // E.g. the target of int[]::new.
    };

    struct InvocationInfo
    {
        std::variant<SymbolId, ArrayConstructorTarget> target = SymbolId::Invalid;
        TypeId receiverType = TypeId::Invalid;
        ExecutableSignature signature; // Signature after replacing type parameters at this use site.
        bool usesVariableArity = false; // Whether this invocation packs arguments into a varargs array.
    };

    enum class SemanticErrorKind : std::uint8_t
    {
        DuplicateDeclaration,
        UnresolvedName,
        AmbiguousName,
        InaccessibleSymbol,
        UnreadableModule,
        UnexportedPackage,
        MissingModule,
        MissingModulePackage,
        DuplicateModuleDirective,
        InvalidModuleDirective,
        InvalidServiceType,
        InvalidServiceProvider,
        CyclicModuleDependency,
        SplitModulePackage,
        InvalidSupertype,
        CyclicInheritance,
        TypeMismatch,
        InvalidOperand,
        InvalidReturn,
        InvalidTypeArgument,
        TypeArgumentOutsideBound,
        NoApplicableOverload,
        AmbiguousOverload,
        DuplicateSuperinterface,
        MissingSupertype,
        InvalidPermittedSubtype,
        InvalidSealedModifier,
        NonStaticMember,
        StaticInterfaceMethodQualifier,
        InvalidSuperQualifier,
        InvalidSuperMethod,
        FinalMethodOverride,
        WeakerMethodAccess,
        StaticOverrideMismatch,
        IncompatibleOverrideReturn,
        IncompatibleOverrideThrows,
        ConflictingInheritedMethods,
        UnimplementedAbstractMethod,
        InvalidCondition,
        IllegalForwardReference,
        AssignmentToFinal,
        MissingReturn,
        InvalidJump,
        InvalidCast,
        InvalidInstantiation,
        MissingEnclosingInstance,
        InvalidEnclosingQualifier,
        InvalidInitializer,
        InitializerCannotComplete,
        UnreachableStatement,
        InvalidSwitchSelector,
        InvalidCaseLabel,
        DuplicateCaseLabel,
        InvalidThrownType,
        UnhandledCheckedException,
        InvalidResourceType,
        UnreachableCatch,
        ShadowedCatch,
        RelatedCatchAlternatives,
        InvalidLambda,
        UninitializedLocal,
        InvalidMethodReference,
        ReassignedBlankFinal,
        InvalidLambdaCapture,
        InvalidClassCapture,
        RecursiveConstructor,
        InvalidIntersectionBound,
        MisplacedConstructorInvocation,
        DuplicateConstructorInvocation,
        InvalidAnnotationType,
        InvalidAnnotationTarget,
        DuplicateAnnotation,
        UnknownAnnotationElement,
        DuplicateAnnotationElement,
        MissingAnnotationElement,
        InvalidAnnotationValue,
        InvalidAnnotationElement,
        DuplicateAnnotationTarget,
        InvalidRepeatableContainer,
        InvalidOverrideAnnotation,
        InvalidFunctionalInterface,
        InvalidSafeVarargs,
        InvalidClassLiteral
    };

    struct SemanticResult;

    struct SemanticError
    {
        SemanticErrorKind kind{};
        SourceUnitId unit = SourceUnitId::Invalid;
        opt<SourceRange> range;
        std::vector<SymbolId> involvedSymbols;
        std::vector<TypeId> involvedTypes;
        opt<ustr> missingClassName;
        ustr name;

        [[nodiscard]] std::string message(const SemanticResult& result) const;
    };

    // The tables and AST bindings of one compilation.
    // The input AST nodes must stay alive at stable addresses while this result is in use.
    struct SemanticResult
    {
        SymbolTable symbols;
        TypeTable types;
        ScopeTable scopes;
        std::unordered_map<SourceUnitId, SourceUnit> sourceUnits;

        std::unordered_map<ustr, SymbolId> packages;
        // Class canonical name to its declaration symbol.
        std::unordered_map<ustr, SymbolId> classes;

        std::unordered_map<const ast::ASTNode*, SymbolId> declarations; // Use individual declarators for int a, b.
        std::unordered_map<const ast::ASTNode*, SymbolId> references; // A name use resolved to one symbol.
        std::unordered_map<const ast::ASTNode*, ScopeId> introducedScopes;
        std::unordered_map<const ast::ASTNode*, LookupContext> lookupContexts; // Use sites with context-dependent visibility.
        std::unordered_map<const ast::TypeNode*, TypeId> writtenTypes;
        std::unordered_map<const ast::Expr*, ExpressionInfo> expressions;
        std::unordered_map<const ast::ASTNode*, InvocationInfo> invocations; // Includes explicit constructor calls.

        std::vector<SemanticError> errors;
    };
} // javac::semantic

#endif //CPPJAVAC_SEMANTICRESULT_H
