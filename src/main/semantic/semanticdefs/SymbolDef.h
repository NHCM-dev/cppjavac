//
// Created by NHCM on 2026/11/29.
//

#ifndef CPPJAVAC_SYMBOLDEF_H
#define CPPJAVAC_SYMBOLDEF_H

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

#include "TypesDef.h"
#include "main/core/DataDef.h"

namespace javac::ast
{
    struct ASTNode;
}

namespace javac::semantic
{
    struct SourceDeclaration
    {
        SourceUnitId unit = SourceUnitId::Invalid;
        const ast::ASTNode* node = nullptr; // Borrowed from the source AST.
    };

    struct ClassFileDeclaration
    {
        Path file; // A class file or its containing archive.
        Path container; // Classpath or module-path entry used to load the class.
        opt<std::string> archiveEntry;
        std::vector<ustr> missingSupertypeNames; // JVM internal names.
        opt<std::vector<ustr>> permittedBinaryNames;
    };

    // Implicit declarations can omit their origin or point to the syntax that introduced them.
    using SymbolOrigin = std::variant<std::monostate, SourceDeclaration, ClassFileDeclaration>;

    struct PackageSymbol
    {
        ustr qualifiedName; // Empty for the unnamed package.
        ScopeId memberScope = ScopeId::Invalid; // Types declared in this package.
    };

    struct ModuleRequirement
    {
        SymbolId module = SymbolId::Invalid;
        bool isStatic = false;
        bool isTransitive = false;
    };

    // One exports or opens directive.
    struct ModulePackageAccess
    {
        SymbolId package = SymbolId::Invalid;
        std::vector<SymbolId> toModules; // Empty when there is no to clause.
    };

    struct ModuleServiceProvider
    {
        SymbolId service = SymbolId::Invalid;
        std::vector<SymbolId> implementations;
    };

    struct ModuleSymbol
    {
        bool isOpen = false;
        bool automatic = false;
        std::vector<SymbolId> packages;
        std::vector<ModuleRequirement> requiresModules;
        std::vector<ModulePackageAccess> exports;
        std::vector<ModulePackageAccess> opens;
        std::vector<SymbolId> uses;
        std::vector<ModuleServiceProvider> provides;
    };

    enum class MemberVisibility : std::uint8_t
    {
        Private,
        Package,
        Protected,
        Public
    };

    enum class TypeDeclarationKind : std::uint8_t
    {
        Class,
        Interface,
        Annotation,
        Enum,
        Record
    };

    enum class AnnotationRetention : std::uint8_t { Class, Source, Runtime };

    // The links between one record component and the declarations associated with it.
    struct RecordComponentSymbols
    {
        SymbolId component = SymbolId::Invalid;
        SymbolId field = SymbolId::Invalid;
        SymbolId accessor = SymbolId::Invalid;
        SymbolId canonicalParameter = SymbolId::Invalid;
    };

    // One type declaration. List<String> and List<Integer> both refer to the same List symbol.
    struct TypeSymbol
    {
        TypeDeclarationKind kind = TypeDeclarationKind::Class;
        ustr canonicalName;
        ustr binaryName; // Can also identify local and anonymous classes.
        ScopeId memberScope = ScopeId::Invalid; // Members declared here; inheritance uses the supertype links.
        std::vector<SymbolId> typeParameters;
        TypeId superclass = TypeId::Invalid;
        std::vector<TypeId> interfaces;
        std::vector<SymbolId> permittedSubtypes;
        std::vector<SymbolId> constructors;
        std::vector<SymbolId> enumConstants; // Declaration order.
        SymbolId enumValuesMethod = SymbolId::Invalid;
        SymbolId enumValueOfMethod = SymbolId::Invalid;
        std::vector<RecordComponentSymbols> recordComponents; // Header order.
        AnnotationRetention annotationRetention = AnnotationRetention::Class;
        opt<std::vector<ustr>> annotationTargets;
        ustr repeatableContainerDescriptor;
    };

    struct TypeParameterSymbol
    {
        std::vector<TypeId> upperBounds; // Includes the implicit Object bound once known.
    };

    struct TypeAliasSymbol
    {
        ScopeId scope = ScopeId::Invalid;
        TypeId target = TypeId::Invalid;
        bool resolving = false;
        bool resolved = false;
    };

    enum class VariableKind : std::uint8_t
    {
        Field,
        EnumConstant,
        RecordComponent,
        Parameter,
        LambdaParameter,
        Local,
        CatchParameter,
        Resource,
        Pattern
    };

    struct VariableSymbol
    {
        VariableKind kind = VariableKind::Local;
        TypeId type = TypeId::Invalid;
        opt<ConstantValue> constantValue;
        std::vector<TypeId> catchAlternatives; // Each alternative of A | B e; type holds the type of e.
    };

    enum class ExecutableKind : std::uint8_t
    {
        Method,
        Constructor,
        AnnotationElement
    };

    struct ExecutableSymbol
    {
        ExecutableKind kind = ExecutableKind::Method;
        std::vector<SymbolId> typeParameters;
        std::vector<SymbolId> parameters; // Formal parameters in order; their types live on their variable symbols.
        TypeId receiverType = TypeId::Invalid; // Separate from formal parameters.
        TypeId returnType = TypeId::Invalid; // Void methods use SpecialType::Void.
        std::vector<TypeId> thrownTypes;
        TypeId externalEnclosingParameter = TypeId::Invalid; // Omitted from source overload resolution.
        bool isVarargs = false;
        bool hasAnnotationDefault = false;
        bool isBridge = false;
    };

    struct LabelSymbol {};

    using SymbolData = std::variant<std::monostate, PackageSymbol, ModuleSymbol, TypeSymbol, TypeParameterSymbol,
        VariableSymbol, ExecutableSymbol, LabelSymbol, TypeAliasSymbol>;

    // A single declaration, stored under its SymbolId in the symbol table.
    struct SymbolRecord
    {
        ustr name; // Simple name, or full module name; empty for unnamed declarations.
        SymbolId owner = SymbolId::Invalid; // E.g. a field is owned by its declaring type.
        SymbolOrigin origin;
        std::vector<FlagType> modifiers; // Effective modifiers, including implicit ones such as interface field static.
        SymbolData data;
    };

    using SymbolTable = std::unordered_map<SymbolId, SymbolRecord>;
} // javac::semantic

#endif //CPPJAVAC_SYMBOLDEF_H
