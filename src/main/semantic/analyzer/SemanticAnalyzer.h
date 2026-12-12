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
#include "main/semantic/ClasspathReader.h"
#include "main/semantic/semanticdefs/SemanticResult.h"
#include "main/util/DataUtil.h"

namespace javac::semantic
{
    inline constexpr ustr_view OBJECT = u"java.lang.Object";
    inline constexpr ustr_view ENUM = u"java.lang.Enum";
    inline constexpr ustr_view RECORD = u"java.lang.Record";
    inline constexpr ustr_view STRING = u"java/lang/String";

    class SemanticAnalyzer
    {
        const std::map<Path, ast::ParserResult>& parserResults;
        ClasspathReader classpathReader;
        std::unordered_map<ustr, SymbolId> sourceTypesByBinaryName;
        // JVM internal name to an external symbol in the current analysis.
        std::unordered_map<ustr, SymbolId> externalTypes;
        std::unordered_set<SymbolId> startedTypeHeaders;

        std::unordered_map<SymbolId, DfsState> constantVariableVisits;

        SemanticResult result = {};

        uint32_t sourceUnitIdCounter = 0;
        SourceUnitId nextSourceUnitId();
        uint32_t typeIdCounter = 0;
        TypeId nextTypeId();
        uint32_t scopeIdCounter = 0;
        ScopeId nextScopeId();
        uint32_t symbolIdCounter = 0;
        SymbolId nextSymbolId();



        TypeId voidTypeId = TypeId::Invalid;
        TypeId typeVoid();

        TypeId booleanTypeId = TypeId::Invalid;
        TypeId typeBoolean();
        TypeId charTypeId = TypeId::Invalid;
        TypeId typeChar();
        TypeId byteTypeId = TypeId::Invalid;
        TypeId typeByte();
        TypeId shortTypeId = TypeId::Invalid;
        TypeId typeShort();
        TypeId intTypeId = TypeId::Invalid;
        TypeId typeInt();
        TypeId longTypeId = TypeId::Invalid;
        TypeId typeLong();
        TypeId floatTypeId = TypeId::Invalid;
        TypeId typeFloat();
        TypeId doubleTypeId = TypeId::Invalid;
        TypeId typeDouble();


        // === Basic tools ===

        void noticeError(
            SemanticErrorKind kind, SourceUnitId sourceUnitId,
            opt<SourceRange> range = std::nullopt,
            const std::vector<SymbolId>& involvedSymbols = {},
            const std::vector<TypeId>& involvedTypes = {},
            opt<ustr> missingClassName = std::nullopt);

        SourceUnitId addSourceUnit(SourceUnit unit);
        SymbolId addSymbol(SymbolRecord symbol);
        ScopeId addScope(ScopeRecord scope);
        TypeId addType(TypeRecord type);


        // Return Invalid if this package has not been registered.
        [[nodiscard]]
        SymbolId findPackage(const ustr& name) const;
        ScopeRecord& packageScope(SymbolId packageId);
        SymbolId getOrAddPackage(const ustr& name, SymbolOrigin origin = {});
        SymbolId addDeclaration(ScopeNames& names, const ast::ASTNode& declaration, SymbolRecord symbol);
        void checkDuplicateDeclaration(const std::vector<ScopeEntry>& entries,
            SourceUnitId unitId, opt<SourceRange> range);
        SymbolId addTypeDeclaration(ScopeNames& names, const ast::TypeDecl& declaration,
            SourceUnitId unitId, SymbolId owner, ScopeId parentScope, TypeSymbol type);
        static TypeDeclarationKind typeDeclarationKind(const ast::TypeDecl& declaration) ;
        TypeId typePrimitive(PrimitiveType type);

        SymbolTable& symbols();
        ScopeTable& scopes();
        TypeTable& types();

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

        SymbolId findTypeByCanonicalName(ustr_view canonicalName) const;
        SymbolId findExternalType(ustr_view internalName) const;
        SymbolId addExternalType(ustr_view internalName, SymbolId id);

        std::unordered_map<SourceUnitId, SourceUnit>& sourceUnits();
        std::unordered_map<ustr, SymbolId>& packages();
        std::unordered_map<const ast::ASTNode*, SymbolId>& declarations();

        const ExpressionInfo* findConstantExpr(const ast::Expr& expr) const;
        // ======



        void readSourceUnits();

        void readPackages(SourceUnitId sourceUnitId);
        void readTopLevelTypes(SourceUnitId sourceUnitId);
        void readImports(SourceUnitId sourceUnitId);

        void readTypeHeaders(SourceUnitId unitId);
        void resolveTypeHeader(const ast::TypeDecl& declaration, SourceUnitId unitId);


        void scanTypeHierarchy(SourceUnitId sourceUnitId, std::unordered_map<SymbolId, DfsState>& visits);
        void checkSealedHierarchy();
        void dfsCyclicInheritance(SymbolId symbolId, std::unordered_map<SymbolId, DfsState>& visits,
            SourceUnitId unitId, opt<SourceRange> range);

        void readFields(SourceUnitId unitId);
        void readMethods(SourceUnitId unitId);
        void readConstantFields(SourceUnitId unitId);
        //void analyzeInitializer(const ast::InitializerDecl* declaration, SourceUnitId unitId);






        opt<ConstantValue> evalConstantVariable(SymbolId symbolId);
        opt<ConstantValue> evalConstantValue(const ast::Expr* input, SourceUnitId sourceUnitId, ScopeId scopeId);
        SymbolId resolveName(const ast::NameExpr& input, SourceUnitId sourceUnitId, ScopeId scopeId);
        SymbolId resolveMember(const ast::MemberAccessExpr& input, SourceUnitId sourceUnitId, ScopeId scopeId, bool requireTypeReceiver = false);
        SymbolId resolveMethod(const ast::CallExpr& input, SourceUnitId sourceUnitId, ScopeId scopeId);
        TypeId resolveExpressionType(const ast::Expr& input, SourceUnitId sourceUnitId, ScopeId scopeId);
        std::pair<TypeId, bool> resolveMemberReceiver(const ast::Expr* input, SourceUnitId sourceUnitId, ScopeId scopeId, bool requireTypeReceiver = false);
        bool sameInvocationType(TypeId left, TypeId right);
        SymbolId lookupField(TypeId receiverType, const ustr& name, SourceUnitId sourceUnitId, ScopeId scopeId, bool requireStatic);
        //void analyzeMethod(const ast::MethodDecl* declaration, SourceUnitId unitId);
        //void analyzeConstructor(const ast::ConstructorDecl* declaration, SourceUnitId unitId);







        SymbolId loadExternalType(ustr_view internalName);
        const LocatedClassFile* readClassFile(ustr_view internalName);
        SymbolId resolveTypeSymbol(ustr_view canonicalName, SourceUnitId unitId);
        bool isTypeAccessible(SymbolId id, SourceUnitId unitId, ScopeId scope);
        std::vector<SymbolId> findSimpleTypeSymbols(const ustr& name, SourceUnitId unitId, ScopeId scope);
        TypeId resolveType(const ast::TypeNode& typeNode, SourceUnitId unitId, ScopeId scopeId);
        opt<TypeId> constantValueType(const ast::TypeNode& typeNode, SourceUnitId sourceUnit, ScopeId scopeId);
        bool isType(TypeId typeId, ustr_view binaryName);




        // Only declares a top level type and its member classes, does not process like inherit analyze or class resolve
        void registerTopLevelType(const ast::TypeDecl* typeDecl, SourceUnitId unitId, SymbolId owner, ScopeId parentScope);
        void registerMemberType(const ast::TypeDecl* typeDecl, SourceUnitId unitId, SymbolId owner);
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
