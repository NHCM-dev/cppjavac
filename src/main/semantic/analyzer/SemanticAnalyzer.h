//
// Created by NHCM on 2026/11/29.
//

#ifndef CPPJAVAC_SEMANTICANALYZER_H
#define CPPJAVAC_SEMANTICANALYZER_H

#include <functional>
#include <initializer_list>
#include <map>
#include <set>
#include <span>
#include <unordered_map>
#include <unordered_set>

#include "main/ast/astdefs/Declarations.h"
#include "main/ast/parser/Parser.h"
#include "main/bytecode/defs/GenericSignature.h"
#include "main/semantic/ClasspathReader.h"
#include "main/semantic/WarningAnalysis.h"
#include "main/semantic/semanticdefs/SemanticResult.h"
#include "main/util/DataUtil.h"

namespace javac::semantic
{
    enum class MemberKind
    {
        Field,
        Method
    };

    enum class InvocationPhase
    {
        Strict,
        Loose,
        VariableArity,
        DefaultArguments
    };

    enum class InferenceRelation
    {
        Equal,
        LowerBound,
        UpperBound,
        Capture
    };

    struct InferenceConstraint
    {
        SymbolId variable;
        TypeId type;
        InferenceRelation relation;
        bool explicitLambdaParameter = false;
        const ast::Expr* captureSite = nullptr;
        std::size_t captureIndex = 0;
        TypeId captureFallback = TypeId::Invalid;
        bool provisionalExceptionInput = false;
    };

    enum class PolyConstraintKind
    {
        Compatibility,
        CheckedExceptions
    };

    struct DeferredPolyConstraint
    {
        std::vector<SymbolId> inputs;
        std::vector<SymbolId> outputs;
        std::vector<SymbolId> provisionalInputs;
        PolyConstraintKind kind;
    };

    struct DeferredPolyConstraints
    {
        std::span<const InferenceConstraint> resolvedInputs;
        std::vector<DeferredPolyConstraint> pending;
        bool applicability = false;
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
        bool retainBounds = false;
        bool applicabilityOnly = false;
        TypeId openReturn = TypeId::Invalid;
        std::vector<SymbolId> variables;
        std::vector<InferenceConstraint> bounds;
    };

    struct ExpressionProbe
    {
        TypeId type = TypeId::Invalid;
        opt<PrimitiveType> primitive;
        bool defaultedTypeArguments = false;
        bool targetIndependent = false;
    };

    struct WrittenTypeArguments
    {
        SourceUnitId source;
        opt<SourceRange> range;
        TypeId type;
    };

    struct CatchRethrow
    {
        std::vector<TypeId> types;
        std::vector<std::pair<const ast::Expr*, ScopeId>> sites;
        bool reassigned = false;
    };

    namespace analyzer_detail
    {
        struct AnnotationMetadata
        {
            opt<std::vector<ustr>> targets;
            bool repeatable = false;
            AnnotationRetention retention = AnnotationRetention::Class;
            ustr containerDescriptor;
        };

        struct Remaining
        {
            unsigned count;
            bool named = false;
        };

        struct ApplicableMethod
        {
            SymbolId symbol;
            std::vector<TypeId> parameters;
            std::vector<TypeId> effectiveParameters;
            TypeId returnType;
            TypeId receiverType;
            std::vector<TypeId> thrownTypes;
            bool defaultedTypeArguments;
            TypeId openReturn;
            std::vector<SymbolId> variables;
            std::vector<InferenceConstraint> bounds;
            std::vector<bool> projectedArguments;
        };

        struct AssignmentState
        {
            bool reachable = true;
            bool hypothetical = false;
            std::unordered_set<SymbolId> assigned;
            std::unordered_set<SymbolId> possiblyAssigned;
            bool operator==(const AssignmentState&) const = default;

            bool hasFlow() const
            {
                return reachable || hypothetical;
            }

            void completeAbruptly()
            {
                reachable = false;
                hypothetical = false;
            }
        };

        struct Branches
        {
            AssignmentState whenTrue;
            AssignmentState whenFalse;
        };

        struct JumpTarget
        {
            ustr_view label;
            bool unlabeledBreak = false;
            bool loop = false;
            const ast::LabeledStatement* gotoLabel = nullptr;
            AssignmentState breaks{.reachable = false};
            AssignmentState continues{.reachable = false};
            std::unordered_set<SymbolId> loopDeclarations;
            std::unordered_map<SymbolId, const ast::Expr*> loopWrites;
        };
    }

    class SemanticAnalyzer
    {
        const std::map<Path, ast::ParserResult>& parserResults;
        ClasspathReader classpathReader;
        LangLevel sourceLevel;
        bool allowUncheckedThrows;
        bool allowImplicitNewCollection;
        bool allowImplicitNewArray;
        bool allowStructureBinding;
        bool allowImplicitNewRecord;
        bool allowVariableShadowing;
        opt<CollectionInitializer> braceInitializer(TypeId target, SourceUnitId unit, ScopeId scope);
        opt<CollectionInitializer> recordInitializer(TypeId target, SymbolId owner, SourceUnitId unit, ScopeId scope);
        opt<std::vector<std::size_t>> recordArgumentOrder(const ast::ArrayInitializerExpr& initializer,
            const CollectionInitializer& record, SourceUnitId unit, bool reportErrors);
        std::unordered_multimap<ustr, SymbolId> sourceTypesByBinaryName;
        std::map<SymbolId, SourceUnitId> stringConcatUnits;
        void prepareStringBuilders();
        // JVM internal name to an external symbol in the current analysis.
        std::map<std::pair<Path, ustr>, SymbolId> externalTypes;
        std::unordered_set<SymbolId> startedTypeHeaders;
        std::unordered_set<SymbolId> loadedExternalMembers;
        std::unordered_map<ustr, SymbolId> namedModules;
        std::unordered_set<SymbolId> resolvedModules;
        std::map<Path, SymbolId> moduleArchives;
        std::map<std::pair<SymbolId, ustr>, SymbolId> modulePackages;
        std::unordered_map<const ast::Expr*, std::vector<std::pair<TypeId, TypeId>>> expressionCaptures;
        bool probingLambdaBody = false;
        ScopeId exceptionProbeScope = ScopeId::Invalid;
        std::vector<TypeId>* exceptionProbeTypes = nullptr;
        std::set<std::pair<TypeId, TypeId>> activeCaptureConversions;

        std::unordered_map<SymbolId, DfsState> constantVariableVisits;
        std::unordered_map<const ast::NewExpr*, std::vector<SemanticError>> anonymousClassErrors;

        std::vector<WrittenTypeArguments> writtenTypeArguments;

        std::unordered_map<SymbolId, CatchRethrow> catchRethrows;
        std::unordered_map<const ast::Statement*, opt<bool>> statementCompletion;
        std::unordered_set<const ast::Statement*> reachableBreaks;
        std::unordered_set<const ast::Statement*> reachableContinues;
        const ast::ConstructorCallStatement* explicitConstructorCall(const ast::ConstructorDecl& constructor) const;

        struct TypeAnnotationSite
        {
            std::span<const ast::Annotation> annotations;
            SourceUnitId unit;
            ScopeId scope;
            bool typeParameter = false;
        };
        std::vector<TypeAnnotationSite> typeAnnotationSites;
        void checkTypeAnnotations();
        void checkAnnotations(std::span<const ast::Annotation* const> annotations, SourceUnitId unit, ScopeId scope,
                              std::initializer_list<ustr_view> targets, SymbolId subject = SymbolId::Invalid);
        void checkAnnotations(std::span<const ast::Annotation> annotations, SourceUnitId unit, ScopeId scope,
                              std::initializer_list<ustr_view> targets);
        void checkAnnotations(std::span<const ast::ModifierFlag> modifiers, SourceUnitId unit, ScopeId scope,
                              std::initializer_list<ustr_view> targets, SymbolId subject = SymbolId::Invalid);
        SymbolId resolveAnnotationType(const ast::Annotation& annotation, SourceUnitId unit, ScopeId scope,
                                       bool diagnose);
        SymbolId analyzeAnnotation(const ast::Annotation& annotation, SourceUnitId unit, ScopeId scope);
        void checkAnnotationValue(const ast::Expr& expression, TypeId expected, SourceUnitId unit, ScopeId scope);
        void checkAnnotationElement(const ast::MethodDecl& method, SymbolId id, SourceUnitId unit, ScopeId scope);
        bool overridesMethod(SymbolId method, SourceUnitId unit);
        bool isSubsignature(SymbolId method, SymbolId inherited, SymbolId context = SymbolId::Invalid);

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
        SymbolId getOrAddPackage(const ustr& name, SymbolOrigin origin = {}, SymbolId module = SymbolId::Invalid);
        SymbolId getOrAddModule(const ustr& name, SymbolOrigin origin = {});
        SymbolId loadRuntimeModule(const ustr& name);
        void readModules();
        void readModuleDirectives();
        void checkModuleServices();
        bool isServiceProvider(SymbolId provider, SymbolId service, SourceUnitId unit);
        void checkSplitPackages();
        bool readsModule(SymbolId from, SymbolId target);
        opt<SemanticErrorKind> moduleAccessError(SymbolId package, SourceUnitId unitId);
        SymbolId declaringPackage(SymbolId symbol);
        Path moduleArchiveFor(ustr_view internalName, SymbolId module);
        SymbolId findVisiblePackage(const ustr& name, SourceUnitId unit);
        void reportInaccessibleType(SymbolId type, SourceUnitId unitId, opt<SourceRange> range);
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
        void registerTypeAlias(const ast::TypeAliasDecl& declaration, SourceUnitId unit, ScopeId scope);
        TypeId resolveTypeAlias(SymbolId id);
        void registerMemberTypes(std::span<const uptr<ast::Decl>> members, SourceUnitId unit, SymbolId owner);
        TypeId analyzeAnonymousClass(const ast::NewExpr& expression, TypeId base, SourceUnitId unitId, ScopeId scope);
        SymbolId analyzeAnonymousBody(const ast::ASTNode& node, std::span<const uptr<ast::Decl>> members,
            TypeId base, SourceUnitId unitId, ScopeId scope);
        SymbolId enclosingType(ScopeId scope);
        void readTypeFields(const ast::ASTNode& declaration, std::span<const uptr<ast::Decl>> members,
            SymbolId owner, SourceUnitId unitId);
        void readTypeMethods(std::span<const uptr<ast::Decl>> members, SymbolId owner, SourceUnitId unitId);
        void registerField(const ast::FieldDecl* fieldDecl, SourceUnitId unitId, SymbolId owner);

        void registerMethod(const ast::MethodDecl* methodDecl, SourceUnitId unitId, SymbolId owner,
            ScopeId localScope = ScopeId::Invalid);
        void analyzeMethodBody(const ast::MethodDecl& method, SourceUnitId unitId);
        void checkExecutableParameter(const ast::ParameterDecl& parameter, SourceUnitId unit, ScopeId scope);
        void registerMethod(const ast::ConstructorDecl* constructorDecl, SourceUnitId unitId, SymbolId owner);
        void registerMethod(const ast::InitializerDecl* initializerDecl, SourceUnitId unitId, SymbolId owner);
        SymbolId addExecutable(const ast::Decl& declaration, SourceUnitId unitId, SymbolId owner,
            const ustr& name, ExecutableKind kind, std::span<const ast::ModifierFlag> modifiers,
            ScopeId localScope = ScopeId::Invalid);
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


        SymbolId resolveName(const ast::NameExpr& input, SourceUnitId sourceUnitId, ScopeId scopeId,
            bool reportErrors = false, bool assignmentTarget = false, TypeId* fieldType = nullptr);
        bool isIllegalForwardReference(const ast::NameExpr& input, SymbolId field, SourceUnitId sourceUnitId,
            ScopeId scopeId);
        SymbolId resolveMember(const ast::MemberAccessExpr& input, SourceUnitId sourceUnitId, ScopeId scopeId,
            bool requireTypeReceiver = false);
        std::pair<TypeId, bool> resolveMemberReceiver(const ast::Expr* input, SourceUnitId sourceUnitId, ScopeId scopeId,
            bool requireTypeReceiver = false);

        SymbolId lookupField(TypeId receiverType, const ustr& name, SourceUnitId sourceUnitId, ScopeId scopeId,
            bool requireStatic, bool superAccess = false, const ast::MemberAccessExpr* use = nullptr);
        TypeId receiverFieldType(TypeId receiver, SymbolId field, const ast::Expr* captureSite);
        bool canAssign(const ast::Expr& input, TypeId source, TypeId target, SourceUnitId sourceUnitId, ScopeId scopeId);
        bool canCastReference(TypeId source, TypeId target);
        bool isReifiable(TypeId type);
        TypeId analyzeInitializer(const ast::Expr* input, TypeId target, SourceUnitId sourceUnitId, ScopeId scopeId);
        TypeId analyzeLambda(const ast::LambdaExpr& input, TypeId target, SourceUnitId sourceUnitId, ScopeId scopeId,
            std::vector<TypeId>* escaping = nullptr);
        void analyzeCondition(const ast::Expr* input, SourceUnitId sourceUnitId, ScopeId scopeId);
        std::vector<SymbolId> findMembers(SymbolId owner, const ustr& name, MemberKind memberKind);
        std::vector<SymbolId> findReceiverMembers(TypeId receiver, const ustr& name, MemberKind memberKind,
            bool superAccess = false);
        std::vector<SymbolId> findStaticImports(const ustr& name, SourceUnitId sourceUnitId, MemberKind memberKind,
            bool onDemand);

        bool isMemberAccessible(SymbolId member, SourceUnitId sourceUnitId, ScopeId scopeId,
            TypeId receiver = TypeId::Invalid, bool superAccess = false);
        bool canCallSuperMethod(SymbolId method, TypeId receiver, ScopeId scope);
        // ======




        // === Method calls ===


        SymbolId resolveMethod(const ast::CallExpr& input, SourceUnitId sourceUnitId, ScopeId scopeId,
            TypeId expected = TypeId::Invalid, InvocationProbe* probe = nullptr);
        InvocationProbe probeInvocation(const ast::CallExpr& input, SourceUnitId sourceUnitId, ScopeId scopeId,
            TypeId expected = TypeId::Invalid, bool retainBounds = false, bool applicabilityOnly = false);
        ExpressionProbe probeExpression(const ast::Expr* input, SourceUnitId sourceUnitId, ScopeId scopeId,
            TypeId expected = TypeId::Invalid, bool loose = false, bool applicabilityOnly = false);
        opt<PrimitiveType> conditionalPrimitive(TypeId type);
        TypeId standaloneConditionalType(const ast::ConditionalExpr& input, const ExpressionProbe& left,
            const ExpressionProbe& right, SourceUnitId sourceUnitId, ScopeId scopeId);
        TypeId analyzeConditional(const ast::ConditionalExpr& input, TypeId expected, SourceUnitId sourceUnitId,
            ScopeId scopeId, bool projected = false);
        bool canProjectInvocationArgument(const ast::Expr* input, TypeId target, SourceUnitId unit, ScopeId scope,
            bool loose, std::span<const TypeId> explicitTypes);
        TypeId analyzeProjectedInvocationArgument(const ast::Expr* input, TypeId target, SourceUnitId unit, ScopeId scope);
        opt<ExecutableSignature> functionalSignature(TypeId target, std::vector<SymbolId>* contracts = nullptr);
        TypeId lambdaTargetType(const ast::LambdaExpr& lambda, TypeId target, SourceUnitId unit, ScopeId scope);
        TypeId writtenLambdaParameterType(const ast::ParameterDecl& parameter, SourceUnitId unit, ScopeId scope);
        TypeId analyzeMethodReference(const ast::MethodRefExpr& input, TypeId target, SourceUnitId sourceUnitId,
            ScopeId scopeId, bool reportErrors = true, InvocationInfo* binding = nullptr, bool inferResult = false,
            InvocationProbe* inference = nullptr, bool checkExceptions = true);
        std::pair<TypeId, bool> resolveReferenceQualifier(const ast::MethodRefExpr& input, SourceUnitId sourceUnitId,
            ScopeId scopeId, bool reportErrors);
        ReferenceShape referenceShape(const ast::MethodRefExpr& input, std::size_t arity, SourceUnitId sourceUnitId,
            ScopeId scopeId, ExecutableSignature* exactSignature = nullptr);
        static const ast::Expr* polyArgument(const ast::Expr* input);
        opt<bool> completesNormally(const ast::Statement& statement) const;
        bool isPotentiallyCompatible(const ast::Expr& input, TypeId target, SourceUnitId sourceUnitId, ScopeId scopeId);
        bool isMoreSpecificPolyTarget(const ast::Expr& input, TypeId left, TypeId right,
            SourceUnitId sourceUnitId, ScopeId scopeId);
        TypeId lambdaResultHint(const ast::LambdaExpr& input, const ExecutableSignature& signature, SourceUnitId unit,
            ScopeId scopeId = ScopeId::Invalid);
        TypeId lambdaExpressionHint(const ast::LambdaExpr& input, const ast::Expr* value,
            const ExecutableSignature& signature, SourceUnitId unit, ScopeId scopeId);
        void ensureConstructors(SymbolId owner);
        TypeId resolveConstructor(const ast::ASTNode& input, TypeId receiver,
            std::span<const ast::TypeNode> typeArguments, std::span<const uptr<ast::Expr>> arguments,
            SourceUnitId sourceUnitId, ScopeId scopeId, bool superAccess = false, TypeId expected = TypeId::Invalid,
            bool inferReceiver = false, InvocationProbe* probe = nullptr);
        static bool usesDiamond(const ast::NewExpr& expression);
        TypeId inferDiamondInterface(TypeId type, TypeId expected);
        TypeId analyzeCreation(const ast::NewExpr& expression, SourceUnitId sourceUnitId, ScopeId scopeId,
            TypeId expected, InvocationProbe* probe = nullptr);
        SymbolId resolveInvocation(const ast::ASTNode& input, const ast::Expr* callee, ustr_view name,
            std::span<const ast::TypeNode> typeArguments, std::span<const uptr<ast::Expr>> arguments,
            std::vector<SymbolId> candidates, TypeId receiver, SourceUnitId sourceUnitId, ScopeId scopeId,
            bool requireStatic, bool qualified, bool superAccess, const std::vector<TypeId>* suppliedArguments = nullptr,
            InvocationProbe* probe = nullptr, TypeId expectedReturn = TypeId::Invalid, bool inferReceiver = false);
        bool hidesMethod(SymbolId method, SymbolId inherited);
        std::unordered_map<SymbolId, TypeId> inheritedMethodBindings(SymbolId method, SymbolId inherited, SymbolId context = SymbolId::Invalid);
        TypeId eraseType(TypeId type);
        bool sameInvocationType(TypeId left, TypeId right);
        bool canInvokeWith(TypeId argument, TypeId parameter, bool loose);
        TypeId commonReferenceType(TypeId left, TypeId right);
        TypeId commonReferenceType(TypeId left, TypeId right, std::vector<std::pair<TypeId, TypeId>>& pending);
        TypeId mergeCommonParameterization(TypeId left, TypeId right, std::vector<std::pair<TypeId, TypeId>>& pending);
        TypeId captureConversion(const ast::Expr& expression, TypeId type);

        void inferInvocationTypes(const ExecutableSymbol& method, TypeId formal, TypeId actual,
            std::unordered_map<SymbolId, TypeId>& bindings);
        void collectInferenceConstraints(const ExecutableSymbol& method, TypeId formal, TypeId actual,
            InferenceRelation relation, std::vector<InferenceConstraint>& constraints);
        bool solveInferenceConstraints(const ExecutableSymbol& method, std::span<const InferenceConstraint> constraints,
            std::unordered_map<SymbolId, TypeId>& bindings, bool useCaptureDefaults = false);
        bool resolveInferenceBounds(const ExecutableSymbol& method, std::span<const InferenceConstraint> bounds,
            std::unordered_map<SymbolId, TypeId>& bindings, bool& changed);
        bool completeInferenceBindings(const ExecutableSymbol& method, std::unordered_map<SymbolId, TypeId>& bindings,
            bool& defaulted);
        bool mentionsInferenceVariable(TypeId type, std::span<const SymbolId> variables);
        void collectSharedGenericUpperBounds(const ExecutableSymbol& method, TypeId first, TypeId second,
            std::vector<InferenceConstraint>& bounds);
        void incorporateInferenceConstraints(const ExecutableSymbol& method, std::vector<InferenceConstraint>& bounds);
        void resolveInferenceCaptures(const ExecutableSymbol& method, std::span<const InferenceConstraint> captures,
            const std::unordered_map<SymbolId, TypeId>& bindings, std::vector<InferenceConstraint>& bounds,
            bool useDefaults);
        bool matchesCaptureUpperBound(TypeId argument, TypeId expected);
        bool matchesInvocationCaptureProjection(TypeId argument, TypeId expected, std::span<const TypeId> explicitTypes);
        void importInvocationBounds(ExecutableSymbol& method, const InvocationProbe& invocation, TypeId target,
            std::vector<InferenceConstraint>& bounds, const ast::Expr* captureSite = nullptr);
        void collectFunctionalThrows(const ExecutableSymbol& method, const ExecutableSignature& function,
            const ExecutableSignature& contextual, std::span<const TypeId> thrown, SourceUnitId unit,
            std::vector<InferenceConstraint>& bounds);
        bool deferPolyConstraint(const ExecutableSymbol& method, const ExecutableSignature& function,
            DeferredPolyConstraints& deferred, PolyConstraintKind kind, bool parameterInputs = true,
            bool returnInputs = false);
        std::vector<TypeId> probeLambdaExceptions(const ast::LambdaExpr& lambda, TypeId target, SourceUnitId unit,
            ScopeId scope);
        bool resolveDeferredInferenceInputs(const ExecutableSymbol& method, std::span<const InferenceConstraint> bounds,
            std::span<const DeferredPolyConstraint> deferred, std::unordered_map<SymbolId, TypeId>& bindings,
            std::vector<InferenceConstraint>& resolved, bool& defaulted);
        ScopeId lambdaInferenceScope(const ast::LambdaExpr& lambda, const ExecutableSignature& function,
            ScopeId scope);
        void collectPolyConstraints(ExecutableSymbol& method, const ast::Expr* expression, TypeId formal,
            SourceUnitId unit, ScopeId scope, const std::unordered_map<SymbolId, TypeId>& bindings,
            std::vector<InferenceConstraint>& constraints, DeferredPolyConstraints& deferred);
        TypeId substituteType(TypeId type, const std::unordered_map<SymbolId, TypeId>& bindings);
        TypeId projectReceiver(TypeId receiver, SymbolId owner, const ast::Expr* captureSite = nullptr);
        std::unordered_map<SymbolId, TypeId> receiverBindings(TypeId receiver);
        // ======




        // === Bodies and expressions ===
        void analyzeBodies(SourceUnitId unitId);
        std::unordered_map<SymbolId, std::size_t> parameterDefaults;
        std::vector<SymbolId> methodsWithDefaults;
        void analyzeDefaultParameters();
        void analyzeTypeBodies(const ast::TypeDecl& type, SourceUnitId unitId);
        void analyzeMemberBodies(const ast::ASTNode& type, std::span<const uptr<ast::Decl>> members,
            SymbolId typeId, SourceUnitId unitId, bool implicitConstructor = true);
        void checkInheritedMethods(const ast::ASTNode& type, SymbolId owner, SourceUnitId unitId);
        void checkDefiniteAssignment(SourceUnitId unitId);
        struct SwitchResults
        {
            TypeId target;
            std::vector<TypeId> values;
        };
        std::vector<SwitchResults> switchResults;
        TypeId analyzeSwitch(const ast::SwitchStatement* statement, const ast::SwitchExpr* expression,
            TypeId expected, SourceUnitId unit, ScopeId parent);
        void analyzeYield(const ast::Expr& value, SourceUnitId unit, ScopeId scope);
        void analyzePattern(const ast::Pattern& pattern, TypeId selector, SourceUnitId unit, ScopeId scope);
        ScopeId patternScope(const ast::Expr* condition, bool matched, ScopeId parent, bool exportNames = false);
        void analyzeStatement(const ast::Statement* input, SourceUnitId sourceUnitId, ScopeId scopeId);
        void analyzeLocal(const ast::VariableDecl& declaration, SourceUnitId sourceUnitId, ScopeId scopeId);
        std::vector<SymbolId> structureMembers(TypeId receiver, SourceUnitId unit, ScopeId scope);
        TypeId enhancedForElement(const ast::EnhancedForStatement& loop, TypeId iterable, SourceUnitId sourceUnitId);

        TypeId analyzeExpression(const ast::Expr* input, SourceUnitId sourceUnitId, ScopeId scopeId,
            TypeId expected = TypeId::Invalid, bool assignmentTarget = false);
        TypeId resolveExpressionType(const ast::Expr& input, SourceUnitId sourceUnitId, ScopeId scopeId,
            TypeId expected = TypeId::Invalid, bool assignmentTarget = false);

        ScopeId fieldInitializerScope(SymbolId field, const ast::ASTNode& declaration);
        bool isStaticContext(const ScopeRecord& scope);
        bool hasEnclosingInstance(SymbolId owner, ScopeId scope);
        TypeId declarationType(SymbolId type);
        bool requiresEnclosingInstance(SymbolId type);
        opt<bool> constantCondition(const ast::Expr* expression) const;
        bool isUncheckedException(TypeId type, SourceUnitId sourceUnitId);
        void checkThrownException(TypeId type, const ast::ASTNode& site, SourceUnitId sourceUnitId, ScopeId scope);
        void checkResourceClose(TypeId type, const ast::TryResource& resource, SourceUnitId sourceUnitId, ScopeId scope);
        void analyzeTryStatement(const ast::TryStatement& statement, SourceUnitId sourceUnitId, ScopeId scope);
        // ======




        // === Constant expressions ===
        opt<ConstantValue> evalConstantVariable(SymbolId symbolId);
        opt<ConstantValue> evalConstantValue(const ast::Expr* input, SourceUnitId sourceUnitId, ScopeId scopeId,
            bool useBindings = false);
        opt<TypeId> constantValueType(const ast::TypeNode& typeNode, SourceUnitId sourceUnit, ScopeId scopeId);
        const ExpressionInfo* findConstantExpr(const ast::Expr& expr) const;
        // ======




        // === External class files ===
        SymbolId loadExternalType(ustr_view internalName, SourceUnitId unit = SourceUnitId::Invalid,
            const Path& preferred = {});
        void loadExternalMembers(SymbolId owner);
        TypeId resolveDescriptorType(const bc::FieldDescriptor& descriptor, const Path& preferred = {});
        TypeId resolveSignatureType(const bc::SignatureType& type, const std::unordered_map<ustr, SymbolId>& variables,
            const Path& preferred = {});
        std::unordered_map<ustr, SymbolId> signatureVariables(SymbolId owner);
        std::vector<SymbolId> registerSignatureParameters(const std::vector<bc::SignatureParameter>& parameters,
            SymbolId owner, std::unordered_map<ustr, SymbolId>& variables);
        void readClassSignature(SymbolId owner, const bc::ClassFile& file);

        // ======



        
        ApiMetadata apiMetadata;
        void readApiFlags(SymbolId id, const bc::ClassFile& file, std::span<const bc::AttributeInfo> attributes);
    public:
        ApiMetadata takeApiMetadata() { return std::move(apiMetadata); }
        SemanticAnalyzer(
            const std::map<Path, ast::ParserResult>& results,
            const std::vector<Path>& classPaths = {}, const std::vector<Path>& modulePaths = {},
            LangLevel sourceLevel = LangLevel::Eight, bool useReleasePlatform = false,
            std::function<void(std::string_view)> logVerbose = {}, bool allowUncheckedThrows = false,
            bool allowImplicitNewCollection = false, bool allowImplicitNewArray = true, bool allowStructureBinding = false,
            bool allowImplicitNewRecord = false, bool allowVariableShadowing = false
            );

        SemanticResult analyze(std::function<void(SemanticError& error, SemanticResult& result)>* errorCallback);
    };
} // javac

#endif //CPPJAVAC_SEMANTICANALYZER_H
