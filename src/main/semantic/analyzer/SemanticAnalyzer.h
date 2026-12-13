//
// Created by NHCM on 2026/11/29.
//

#ifndef CPPJAVAC_SEMANTICANALYZER_H
#define CPPJAVAC_SEMANTICANALYZER_H

#include <map>
#include <span>
#include <unordered_set>

#include "main/ast/astdefs/Declarations.h"
#include "main/ast/parser/Parser.h"
#include "main/bytecode/defs/GenericSignature.h"
#include "main/semantic/ClasspathReader.h"
#include "main/semantic/semanticdefs/SemanticResult.h"
#include "main/util/DataUtil.h"

namespace javac::semantic
{
    class SemanticAnalyzer
    {
        const std::map<Path, ast::ParserResult>& parserResults;
        ClasspathReader classpathReader;
        std::unordered_map<ustr, SymbolId> sourceTypesByBinaryName;
        // JVM internal name to an external symbol in the current analysis.
        std::unordered_map<ustr, SymbolId> externalTypes;
        std::unordered_set<SymbolId> startedTypeHeaders;
        std::unordered_set<SymbolId> loadedExternalMembers;

        std::unordered_map<SymbolId, DfsState> constantVariableVisits;
        std::unordered_map<const ast::NewExpr*, std::vector<SemanticError>> anonymousClassErrors;
        struct WrittenTypeArguments
        {
            SourceUnitId source;
            opt<SourceRange> range;
            TypeId type;
        };
        std::vector<WrittenTypeArguments> writtenTypeArguments;

        SemanticResult result = {};

        uint32_t sourceUnitIdCounter = 0;
        uint32_t typeIdCounter = 0;
        uint32_t scopeIdCounter = 0;
        uint32_t symbolIdCounter = 0;

        TypeId voidTypeId = TypeId::Invalid;
        TypeId booleanTypeId = TypeId::Invalid;
        TypeId charTypeId = TypeId::Invalid;
        TypeId byteTypeId = TypeId::Invalid;
        TypeId shortTypeId = TypeId::Invalid;
        TypeId intTypeId = TypeId::Invalid;
        TypeId longTypeId = TypeId::Invalid;
        TypeId floatTypeId = TypeId::Invalid;
        TypeId doubleTypeId = TypeId::Invalid;


        // === Basic tools ===
        void noticeError(SemanticErrorKind kind, SourceUnitId sourceUnitId,
            opt<SourceRange> range = std::nullopt,
            const std::vector<SymbolId>& involvedSymbols = {},
            const std::vector<TypeId>& involvedTypes = {},
            opt<ustr> missingClassName = std::nullopt, ustr_view name = {});

        SourceUnitId nextSourceUnitId();
        TypeId nextTypeId();
        ScopeId nextScopeId();
        SymbolId nextSymbolId();

        SourceUnitId addSourceUnit(SourceUnit unit);
        SymbolId addSymbol(SymbolRecord symbol);
        ScopeId addScope(ScopeRecord scope);
        TypeId addType(TypeRecord type);

        SymbolTable& symbols();
        ScopeTable& scopes();
        TypeTable& types();
        std::unordered_map<SourceUnitId, SourceUnit>& sourceUnits();
        std::unordered_map<ustr, SymbolId>& packages();
        std::unordered_map<const ast::ASTNode*, SymbolId>& declarations();

        SourceUnit& querySourceUnit(SourceUnitId id);
        SymbolRecord& querySymbol(SymbolId id);
        ScopeRecord& queryScope(ScopeId id);
        TypeRecord& queryType(TypeId id);

        PackageSymbol& queryAsPackageSymbol(SymbolId id);
        TypeSymbol& queryAsTypeSymbol(SymbolId id);
        ModuleSymbol& queryAsModuleSymbol(SymbolId id);
        TypeParameterSymbol& queryAsTypeParameterSymbol(SymbolId id);
        VariableSymbol& queryAsVariableSymbol(SymbolId id);
        ExecutableSymbol& queryAsExecutableSymbol(SymbolId id);
        LabelSymbol& queryAsLabelSymbol(SymbolId id);

        // Returns Invalid if this package has not been registered.
        [[nodiscard]] SymbolId findPackage(const ustr& name) const;
        ScopeRecord& packageScope(SymbolId packageId);
        SymbolId getOrAddPackage(const ustr& name, SymbolOrigin origin = {});
        // ======




        // === Source analysis passes ===
        void readSourceUnits();
        void readPackages(SourceUnitId sourceUnitId);
        void readTopLevelTypes(SourceUnitId sourceUnitId);
        void readImports(SourceUnitId sourceUnitId);
        void validateStaticImports(SourceUnitId sourceUnitId);

        void readTypeHeaders(SourceUnitId unitId);
        void resolveTypeHeader(const ast::TypeDecl& declaration, SourceUnitId unitId);

        void scanTypeHierarchy(SourceUnitId sourceUnitId, std::unordered_map<SymbolId, DfsState>& visits);
        void dfsCyclicInheritance(SymbolId symbolId, std::unordered_map<SymbolId, DfsState>& visits,
            SourceUnitId unitId, opt<SourceRange> range);
        void checkSealedHierarchy();

        void readFields(SourceUnitId unitId);
        void readMethods(SourceUnitId unitId);
        void readConstantFields(SourceUnitId unitId);
        // ======




        // === Declaration registration ===
        SymbolId addDeclaration(ScopeNames& names, const ast::ASTNode& declaration, SymbolRecord symbol);
        void checkDuplicateDeclaration(const std::vector<ScopeEntry>& entries, SourceUnitId unitId,
            opt<SourceRange> range);

        static TypeDeclarationKind typeDeclarationKind(const ast::TypeDecl& declaration);
        SymbolId addTypeDeclaration(ScopeNames& names, const ast::TypeDecl& declaration,
            SourceUnitId unitId, SymbolId owner, ScopeId parentScope, TypeSymbol type);

        // Registers type declarations before resolving their headers.
        void registerTopLevelType(const ast::TypeDecl* typeDecl, SourceUnitId unitId, SymbolId owner, ScopeId parentScope);
        void registerMemberType(const ast::TypeDecl* typeDecl, SourceUnitId unitId, SymbolId owner);
        void registerLocalType(const ast::TypeDecl& declaration, SourceUnitId unitId, ScopeId scope);
        TypeId analyzeAnonymousClass(const ast::NewExpr& expression, TypeId base, SourceUnitId unitId, ScopeId scope);
        SymbolId enclosingType(ScopeId scope);
        void readTypeFields(const ast::ASTNode& declaration, std::span<const uptr<ast::Decl>> members,
            SymbolId owner, SourceUnitId unitId);
        void readTypeMethods(std::span<const uptr<ast::Decl>> members, SymbolId owner, SourceUnitId unitId);
        void registerField(const ast::FieldDecl* fieldDecl, SourceUnitId unitId, SymbolId owner);

        void registerMethod(const ast::MethodDecl* methodDecl, SourceUnitId unitId, SymbolId owner);
        void registerMethod(const ast::ConstructorDecl* constructorDecl, SourceUnitId unitId, SymbolId owner);
        void registerMethod(const ast::InitializerDecl* initializerDecl, SourceUnitId unitId, SymbolId owner);
        SymbolId addExecutable(const ast::Decl& declaration, SourceUnitId unitId, SymbolId owner,
            const ustr& name, ExecutableKind kind, std::span<const ast::ModifierFlag> modifiers);
        void resolveExecutableParameters(SymbolId id, std::span<const ast::GenericParameter> typeParameters,
            std::span<const uptr<ast::ParameterDecl>> parameters, const opt<ast::ReceiverParameter>& receiver,
            std::span<const ast::TypeNode> thrownTypes);
        opt<ustr> erasedParameterType(TypeId id);
        void checkDuplicateExecutable(SymbolId id, std::span<const SymbolId> candidates);
        // ======




        // === Types ===
        TypeId typeVoid();
        TypeId typeBoolean();
        TypeId typeChar();
        TypeId typeByte();
        TypeId typeShort();
        TypeId typeInt();
        TypeId typeLong();
        TypeId typeFloat();
        TypeId typeDouble();
        TypeId typePrimitive(PrimitiveType type);

        TypeId resolveType(const ast::TypeNode& typeNode, SourceUnitId unitId, ScopeId scopeId, bool reportErrors = true,
            TypeId enclosingType = TypeId::Invalid);
        void checkWrittenTypeArguments();
        SymbolId resolveTypeSymbol(ustr_view canonicalName, SourceUnitId unitId);
        SymbolId findTypeByCanonicalName(ustr_view canonicalName) const;
        std::vector<SymbolId> findSimpleTypeSymbols(const ustr& name, SourceUnitId unitId, ScopeId scope);
        std::vector<SymbolId> findMemberTypes(SymbolId owner, const ustr& name, SourceUnitId unitId);

        bool isType(TypeId typeId, ustr_view binaryName);
        bool isSubtypeOf(SymbolId type, SymbolId target);
        bool isTypeAccessible(SymbolId id, SourceUnitId unitId, ScopeId scope);
        // ======




        // === Names and members ===
        enum class MemberKind
        {
            Field,
            Method
        };

        SymbolId resolveName(const ast::NameExpr& input, SourceUnitId sourceUnitId, ScopeId scopeId,
            bool reportErrors = false, bool assignmentTarget = false);
        bool isIllegalForwardReference(const ast::NameExpr& input, SymbolId field, SourceUnitId sourceUnitId,
            ScopeId scopeId);
        SymbolId resolveMember(const ast::MemberAccessExpr& input, SourceUnitId sourceUnitId, ScopeId scopeId,
            bool requireTypeReceiver = false);
        std::pair<TypeId, bool> resolveMemberReceiver(const ast::Expr* input, SourceUnitId sourceUnitId, ScopeId scopeId,
            bool requireTypeReceiver = false);

        SymbolId lookupField(TypeId receiverType, const ustr& name, SourceUnitId sourceUnitId, ScopeId scopeId,
            bool requireStatic, bool superAccess = false, const ast::MemberAccessExpr* use = nullptr);
        TypeId receiverFieldType(TypeId receiver, SymbolId field);
        bool canAssign(const ast::Expr& input, TypeId source, TypeId target, SourceUnitId sourceUnitId, ScopeId scopeId);
        TypeId analyzeInitializer(const ast::Expr* input, TypeId target, SourceUnitId sourceUnitId, ScopeId scopeId);
        TypeId analyzeLambda(const ast::LambdaExpr& input, TypeId target, SourceUnitId sourceUnitId, ScopeId scopeId);
        void analyzeCondition(const ast::Expr* input, SourceUnitId sourceUnitId, ScopeId scopeId);
        std::vector<SymbolId> findMembers(SymbolId owner, const ustr& name, MemberKind memberKind);
        std::vector<SymbolId> findReceiverMembers(TypeId receiver, const ustr& name, MemberKind memberKind);
        std::vector<SymbolId> findStaticImports(const ustr& name, SourceUnitId sourceUnitId, MemberKind memberKind,
            bool onDemand);

        bool isMemberAccessible(SymbolId member, SourceUnitId sourceUnitId, ScopeId scopeId,
            TypeId receiver = TypeId::Invalid, bool superAccess = false);
        // ======




        // === Method calls ===
        enum class InvocationPhase
        {
            Strict,
            Loose,
            VariableArity
        };

        enum class ReferenceShape
        {
            None,
            Exact,
            Inexact
        };

        struct InvocationProbe
        {
            InvocationInfo invocation;
            bool defaultedTypeArguments = false;
        };

        struct ExpressionProbe
        {
            TypeId type = TypeId::Invalid;
            opt<PrimitiveType> primitive;
            bool defaultedTypeArguments = false;
        };

        SymbolId resolveMethod(const ast::CallExpr& input, SourceUnitId sourceUnitId, ScopeId scopeId,
            TypeId expected = TypeId::Invalid, InvocationProbe* probe = nullptr);
        InvocationProbe probeInvocation(const ast::CallExpr& input, SourceUnitId sourceUnitId, ScopeId scopeId,
            TypeId expected = TypeId::Invalid);
        ExpressionProbe probeExpression(const ast::Expr* input, SourceUnitId sourceUnitId, ScopeId scopeId,
            TypeId expected = TypeId::Invalid, bool loose = false);
        opt<PrimitiveType> conditionalPrimitive(TypeId type);
        TypeId standaloneConditionalType(const ast::ConditionalExpr& input, const ExpressionProbe& left,
            const ExpressionProbe& right, SourceUnitId sourceUnitId, ScopeId scopeId);
        TypeId analyzeConditional(const ast::ConditionalExpr& input, TypeId expected, SourceUnitId sourceUnitId,
            ScopeId scopeId);
        opt<ExecutableSignature> functionalSignature(TypeId target);
        TypeId analyzeMethodReference(const ast::MethodRefExpr& input, TypeId target, SourceUnitId sourceUnitId,
            ScopeId scopeId, bool reportErrors = true, InvocationInfo* binding = nullptr);
        std::pair<TypeId, bool> resolveReferenceQualifier(const ast::MethodRefExpr& input, SourceUnitId sourceUnitId,
            ScopeId scopeId, bool reportErrors);
        ReferenceShape referenceShape(const ast::MethodRefExpr& input, std::size_t arity, SourceUnitId sourceUnitId,
            ScopeId scopeId);
        static const ast::Expr* polyArgument(const ast::Expr* input);
        static opt<bool> completesNormally(const ast::Statement& statement);
        bool isPotentiallyCompatible(const ast::Expr& input, TypeId target, SourceUnitId sourceUnitId, ScopeId scopeId);
        bool isMoreSpecificPolyTarget(const ast::Expr& input, TypeId left, TypeId right,
            SourceUnitId sourceUnitId, ScopeId scopeId);
        TypeId lambdaResultHint(const ast::LambdaExpr& input, const ExecutableSignature& signature, SourceUnitId unit,
            ScopeId scopeId = ScopeId::Invalid);
        void ensureConstructors(SymbolId owner);
        void resolveConstructor(const ast::ASTNode& input, TypeId receiver,
            std::span<const ast::TypeNode> typeArguments, std::span<const uptr<ast::Expr>> arguments,
            SourceUnitId sourceUnitId, ScopeId scopeId, bool superAccess = false);
        SymbolId resolveInvocation(const ast::ASTNode& input, const ast::Expr* callee, ustr_view name,
            std::span<const ast::TypeNode> typeArguments, std::span<const uptr<ast::Expr>> arguments,
            std::vector<SymbolId> candidates, TypeId receiver, SourceUnitId sourceUnitId, ScopeId scopeId,
            bool requireStatic, bool qualified, bool superAccess, const std::vector<TypeId>* suppliedArguments = nullptr,
            InvocationProbe* probe = nullptr, TypeId expectedReturn = TypeId::Invalid);
        bool hidesMethod(SymbolId method, SymbolId inherited);
        std::unordered_map<SymbolId, TypeId> inheritedMethodBindings(SymbolId method, SymbolId inherited);
        bool sameInvocationType(TypeId left, TypeId right);
        bool canInvokeWith(TypeId argument, TypeId parameter, bool loose);
        TypeId commonReferenceType(TypeId left, TypeId right);

        void inferInvocationTypes(const ExecutableSymbol& method, TypeId formal, TypeId actual,
            std::unordered_map<SymbolId, TypeId>& bindings, bool targetConstraint = false);
        TypeId substituteType(TypeId type, const std::unordered_map<SymbolId, TypeId>& bindings);
        TypeId projectReceiver(TypeId receiver, SymbolId owner);
        std::unordered_map<SymbolId, TypeId> receiverBindings(TypeId receiver);
        // ======




        // === Bodies and expressions ===
        void analyzeBodies(SourceUnitId unitId);
        void analyzeTypeBodies(const ast::TypeDecl& type, SourceUnitId unitId);
        void analyzeMemberBodies(const ast::ASTNode& type, std::span<const uptr<ast::Decl>> members,
            SymbolId typeId, SourceUnitId unitId, bool implicitConstructor = true);
        void checkInheritedMethods(const ast::ASTNode& type, SymbolId owner, SourceUnitId unitId);
        void checkDefiniteAssignment(SourceUnitId unitId);
        void analyzeStatement(const ast::Statement* input, SourceUnitId sourceUnitId, ScopeId scopeId);
        void analyzeLocal(const ast::VariableDecl& declaration, SourceUnitId sourceUnitId, ScopeId scopeId);

        TypeId analyzeExpression(const ast::Expr* input, SourceUnitId sourceUnitId, ScopeId scopeId,
            TypeId expected = TypeId::Invalid, bool assignmentTarget = false);
        TypeId resolveExpressionType(const ast::Expr& input, SourceUnitId sourceUnitId, ScopeId scopeId,
            TypeId expected = TypeId::Invalid, bool assignmentTarget = false);

        ScopeId fieldInitializerScope(SymbolId field, const ast::VariableDeclarator& declaration);
        bool isStaticContext(const ScopeRecord& scope);
        bool hasEnclosingInstance(SymbolId owner, ScopeId scope);
        bool requiresEnclosingInstance(SymbolId type);
        void checkThrownException(TypeId type, const ast::ASTNode& site, SourceUnitId sourceUnitId, ScopeId scope);
        // ======




        // === Constant expressions ===
        opt<ConstantValue> evalConstantVariable(SymbolId symbolId);
        opt<ConstantValue> evalConstantValue(const ast::Expr* input, SourceUnitId sourceUnitId, ScopeId scopeId);
        opt<TypeId> constantValueType(const ast::TypeNode& typeNode, SourceUnitId sourceUnit, ScopeId scopeId);
        const ExpressionInfo* findConstantExpr(const ast::Expr& expr) const;
        // ======




        // === External class files ===
        const LocatedClassFile* readClassFile(ustr_view internalName);
        SymbolId loadExternalType(ustr_view internalName);
        void loadExternalMembers(SymbolId owner);
        TypeId resolveDescriptorType(const bc::FieldDescriptor& descriptor);
        TypeId resolveSignatureType(const bc::SignatureType& type, const std::unordered_map<ustr, SymbolId>& variables);
        std::unordered_map<ustr, SymbolId> signatureVariables(SymbolId owner);
        std::vector<SymbolId> registerSignatureParameters(const std::vector<bc::SignatureParameter>& parameters,
            SymbolId owner, std::unordered_map<ustr, SymbolId>& variables);
        void readClassSignature(SymbolId owner, const bc::ClassFile& file);

        SymbolId findExternalType(ustr_view internalName) const;
        SymbolId addExternalType(ustr_view internalName, SymbolId id);
        // ======



        
    public:
        SemanticAnalyzer(
            const std::map<Path, ast::ParserResult>& results,
            const std::vector<Path>& classPaths = {}
            );

        SemanticResult analyze();
    };

    class ClassFinder
    {
    public:

    };
} // javac

#endif //CPPJAVAC_SEMANTICANALYZER_H
