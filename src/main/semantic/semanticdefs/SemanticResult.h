//
// Created by NHCM on 2026/11/29.
//

#ifndef CPPJAVAC_SEMANTICRESULT_H
#define CPPJAVAC_SEMANTICRESULT_H

#include <cstdint>
#include <map>
#include <optional>
#include <unordered_map>
#include <variant>
#include <vector>

#include "main/ast/parser/Parser.h"
#include "ScopeDef.h"
#include "SemanticLookup.h"

namespace javac::ast
{
    struct CompilationUnit;
    struct EnhancedForStatement;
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

    struct CollectionInitializer
    {
        SymbolId constructor = SymbolId::Invalid;
        SymbolId insertion = SymbolId::Invalid;
        std::vector<TypeId> elementTypes;
        TypeId recordType = TypeId::Invalid;
        std::vector<ustr> recordComponents;
        std::vector<std::size_t> argumentParameterOrder;
        opt<jint> initialCapacity;
    };

    struct ExpressionInfo
    {
        TypeId type = TypeId::Invalid;
        TypeId targetType = TypeId::Invalid; // Contextual target for an expression such as a lambda.
        opt<ConstantValue> constantValue;
        opt<CollectionInitializer> collectionInitializer;
        SymbolId structureMember = SymbolId::Invalid;
    };

    struct ArrayConstructorTarget
    {
        TypeId arrayType = TypeId::Invalid; // E.g. the target of int[]::new.
    };

    struct GotoBinding
    {
        const ast::LabeledStatement* target;
        ScopeId sourceScope;
    };

    struct InvocationInfo
    {
        std::variant<SymbolId, ArrayConstructorTarget> target = SymbolId::Invalid;
        TypeId receiverType = TypeId::Invalid;
        ExecutableSignature signature; // Signature after replacing type parameters at this use site.
        bool usesVariableArity = false; // Whether this invocation packs arguments into a varargs array.
        bool usesDefaultArguments = false;
    };

    struct FunctionalTarget
    {
        TypeId groundType = TypeId::Invalid;
        ExecutableSignature signature;
        std::vector<SymbolId> contracts;
        bool boundReference = false;
    };

    struct EnhancedForInvocations
    {
        InvocationInfo iterator;
        InvocationInfo hasNext;
        InvocationInfo next;
    };

    enum class SemanticErrorKind : std::uint8_t
    {
        DuplicateDeclaration,
        CyclicTypeAlias,
        InvalidLocalFunctionCapture,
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
        InvalidGoto,
        InvalidCast,
        InvalidInstantiation,
        MissingEnclosingInstance,
        InvalidEnclosingQualifier,
        InvalidInitializer,
        InvalidCollectionEntry,
        InvalidRecordInitializerArity,
        MissingRecordInitializerConstructor,
        InvalidRecordDesignator,
        DuplicateRecordDesignator,
        MissingRecordDesignator,
        InvalidStructureBinding,
        InvalidInferredLocalType,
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
        InvalidDefaultParameter,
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

    struct MethodBridge
    {
        SymbolId owner;
        SymbolId implementation;
        SymbolId contract;
    };

    struct EnclosingClass
    {
        SymbolId outerField = SymbolId::Invalid;
        std::vector<std::pair<SymbolId, SymbolId>> captures; // Original variable and generated field, in constructor order.
    };

    struct FieldAccessors
    {
        SymbolId read = SymbolId::Invalid;
        SymbolId write = SymbolId::Invalid;
    };

    // The tables and AST bindings of one compilation.
    // The input AST nodes must stay alive at stable addresses while this result is in use.
    struct SemanticResult
    {
        // Shared by all lowering passes and compilation units. Initialized once after analysis.
        struct LoweringIndex
        {
            uint32_t lastType = 0, lastSymbol = 0, lastScope = 0;
            std::unordered_map<PrimitiveType, TypeId> primitives;
            std::unordered_map<SpecialType, TypeId> specials;
            std::unordered_map<SymbolId, TypeId> declared;
            std::unordered_map<TypeId, TypeId> arrays;
        } lowering;

        SymbolTable symbols;
        TypeTable types;
        ScopeTable scopes;
        std::unordered_map<SourceUnitId, SourceUnit> sourceUnits;
        std::vector<MethodBridge> methodBridges;
        std::unordered_map<SymbolId, EnclosingClass> enclosingClasses;
        // Method-reference emission uses the original target signature to adapt these bridges.
        std::unordered_map<const ast::ASTNode*, SymbolId> methodReferenceAccessors;

        // Private accesses retain their lvalue AST so an update can share one receiver.
        std::unordered_map<const ast::Expr*, FieldAccessors> privateFieldAccesses;
        std::unordered_map<SymbolId, SymbolId> stringBuilders; // Runtime StringBuilder resolved for each module using concatenation.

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
        std::unordered_map<const ast::GotoStatement*, GotoBinding> gotoTargets;
        std::unordered_map<const ast::LabeledStatement*, std::vector<SymbolId>> gotoEntryLocals;

        std::unordered_map<const ast::EnhancedForStatement*, EnhancedForInvocations> enhancedForInvocations;
        std::unordered_map<const ast::Expr*, FunctionalTarget> functionalTargets;
        std::unordered_map<SymbolId, std::vector<SymbolId>> localFunctionCaptures;

        std::vector<SemanticError> errors;

        // find returns nullptr or nullopt for missing bindings or a different symbol kind.
        // require throws std::logic_error when its semantic precondition is not met.
        [[nodiscard]] const SymbolRecord* findSymbol(SymbolId key) const;
        [[nodiscard]] const SymbolRecord& requireSymbol(SymbolId key) const;
        [[nodiscard]] const TypeRecord* findType(TypeId key) const;
        [[nodiscard]] const TypeRecord& requireType(TypeId key) const;
        [[nodiscard]] const ScopeRecord* findScope(ScopeId key) const;
        [[nodiscard]] const ScopeRecord& requireScope(ScopeId key) const;
        [[nodiscard]] const SourceUnit* findSourceUnit(SourceUnitId key) const;
        [[nodiscard]] const SourceUnit& requireSourceUnit(SourceUnitId key) const;
        [[nodiscard]] const ExpressionInfo* findExpression(const ast::Expr& key) const;
        [[nodiscard]] const ExpressionInfo& requireExpression(const ast::Expr& key) const;
        [[nodiscard]] const InvocationInfo* findInvocation(const ast::ASTNode& key) const;
        [[nodiscard]] const InvocationInfo& requireInvocation(const ast::ASTNode& key) const;
        [[nodiscard]] opt<SymbolId> findDeclarationId(const ast::ASTNode& node) const;
        [[nodiscard]] SymbolId requireDeclarationId(const ast::ASTNode& node) const;
        [[nodiscard]] opt<SymbolId> findReferenceId(const ast::ASTNode& node) const;
        [[nodiscard]] SymbolId requireReferenceId(const ast::ASTNode& node) const;
        [[nodiscard]] opt<TypeId> findWrittenTypeId(const ast::TypeNode& node) const;
        [[nodiscard]] TypeId requireWrittenTypeId(const ast::TypeNode& node) const;
        [[nodiscard]] opt<ScopeId> findIntroducedScopeId(const ast::ASTNode& node) const;
        [[nodiscard]] ScopeId requireIntroducedScopeId(const ast::ASTNode& node) const;
        [[nodiscard]] const TypeSymbol* findTypeSymbol(SymbolId id) const;
        [[nodiscard]] const TypeSymbol& requireTypeSymbol(SymbolId id) const;
        [[nodiscard]] const VariableSymbol* findVariable(SymbolId id) const;
        [[nodiscard]] const VariableSymbol& requireVariable(SymbolId id) const;
        [[nodiscard]] const ExecutableSymbol* findExecutable(SymbolId id) const;
        [[nodiscard]] const ExecutableSymbol& requireExecutable(SymbolId id) const;
        [[nodiscard]] const TypeParameterSymbol* findTypeParameter(SymbolId id) const;
        [[nodiscard]] const TypeParameterSymbol& requireTypeParameter(SymbolId id) const;
        [[nodiscard]] const PackageSymbol* findPackage(SymbolId id) const;
        [[nodiscard]] const PackageSymbol& requirePackage(SymbolId id) const;
        [[nodiscard]] const ModuleSymbol* findModule(SymbolId id) const;
        [[nodiscard]] const ModuleSymbol& requireModule(SymbolId id) const;
        [[nodiscard]] const SymbolRecord& requireDeclaredSymbol(const ast::ASTNode& node) const;
        [[nodiscard]] const SymbolRecord& requireReferencedSymbol(const ast::ASTNode& node) const;
        [[nodiscard]] const TypeSymbol& requireDeclaredTypeSymbol(TypeId id) const;
        [[nodiscard]] const TypeSymbol& requireOwningType(const SymbolRecord& member) const;
        [[nodiscard]] const VariableSymbol& requireParameter(const ExecutableSymbol& executable, std::size_t index) const;
        [[nodiscard]] TypeId requireExpressionType(const ast::Expr& expr) const;
        [[nodiscard]] opt<ResolvedExecutableCall> findExecutableCall(const ast::ASTNode& node) const;
        [[nodiscard]] ResolvedExecutableCall requireExecutableCall(const ast::ASTNode& node) const;
    };
} // javac::semantic

#endif //CPPJAVAC_SEMANTICRESULT_H
