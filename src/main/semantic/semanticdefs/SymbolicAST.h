#ifndef CPPJAVAC_SYMBOLICAST_H
#define CPPJAVAC_SYMBOLICAST_H

#include <map>

#include "main/ast/astdefs/Expressions.h"
#include "main/semantic/semanticdefs/ScopeDef.h"
#include "main/semantic/semanticdefs/SymbolDef.h"

namespace javac::symbolic
{
    using semantic::SymbolId;
    using semantic::TypeId;

    enum class NodeId : std::uint32_t { Invalid };
    enum class Dispatch { Static, Virtual, Interface, Special, ArrayConstructor };

    struct Symbol
    {
        SymbolId id = SymbolId::Invalid;
        ustr name;
        ustr qualifiedName;
        SymbolId owner = SymbolId::Invalid;
        std::vector<FlagType> modifiers;
        semantic::SymbolData data;
        opt<Path> file;
    };

    struct Invocation
    {
        const Symbol* target = nullptr;
        TypeId arrayType = TypeId::Invalid;
        TypeId receiverType = TypeId::Invalid;
        semantic::ExecutableSignature signature;
        Dispatch dispatch = Dispatch::Virtual;
    };

    struct Node
    {
        virtual ~Node() = default;

        NodeId id = NodeId::Invalid;
        opt<SourceRange> range;
        semantic::ScopeId scope = semantic::ScopeId::Invalid;
    };

    struct NamedDeclaration
    {
        const Symbol* symbol = nullptr;
        ustr name; // Used only when there is no symbol.
    };

    struct Reference
    {
        const Symbol* reference = nullptr;
        ustr name; // Used only for constructs without a symbol.
    };

    struct Invocable
    {
        const Symbol* reference = nullptr;
        opt<Invocation> invocation;
    };

    struct VariableType
    {
        TypeId type = TypeId::Invalid;
    };

    struct TypedVariable : NamedDeclaration, VariableType {};

    struct Decl : Node, NamedDeclaration {};
    struct Statement : Node {};
    struct Pattern : Node { const Symbol* accessor = nullptr; };

    struct Expr : Node
    {
        TypeId type = TypeId::Invalid;
        TypeId targetType = TypeId::Invalid;
        opt<ConstantValue> constantValue;
        opt<semantic::LookupContext> lookup;
    };

    struct ValueReferenceExpr : Expr, Reference
    {
        const Symbol* readAccessor = nullptr;
        const Symbol* writeAccessor = nullptr;
    };

    struct JumpStatement : Statement, Reference
    {
        NodeId destination = NodeId::Invalid;
    };

    struct BinaryExpr : Expr
    {
        uptr<Expr> left;
        uptr<Expr> right;
    };

    struct ModifierFlag;
    struct GenericParameter;
    struct ReceiverParameter;
    struct ParameterDecl;
    struct TypeNode;
    struct BlockStatement;
    struct SwitchCase;

    struct ExecutableDecl : Decl
    {
        std::vector<uptr<ModifierFlag>> modifiers;
        std::vector<uptr<GenericParameter>> typeParameters;
        uptr<ReceiverParameter> receiverParam;
        std::vector<uptr<ParameterDecl>> parameters;
        std::vector<uptr<TypeNode>> thrownTypes;
        uptr<BlockStatement> body;
    };

    struct TypeDecl : Decl
    {
        struct Capture
        {
            const Symbol* variable = nullptr;
            const Symbol* field = nullptr;
        };

        std::vector<uptr<ModifierFlag>> modifiers;
        std::vector<uptr<Decl>> members;
        const Symbol* implicitSuperConstructor = nullptr;
        const Symbol* outerField = nullptr;
        std::vector<Capture> captures; // Constructor order.
    };

    struct SwitchBody
    {
        uptr<Expr> selectorExpr;
        std::vector<uptr<SwitchCase>> cases;
    };

    struct EmptyDecl final : Decl {};

    struct AnnotationDecl final : TypeDecl {};

    struct AnnotationArg final : Node, Reference
    {
        uptr<Expr> value;
        opt<ustr> argumentName;
    };

    struct Annotation final : Expr, Reference
    {
        std::vector<uptr<AnnotationArg>> arguments;
    };

    struct ModifierFlag final : Node
    {
        opt<FlagType> flagType;
        uptr<Annotation> annotation;
    };

    struct ArrayDimension final : Node
    {
        std::vector<uptr<Annotation>> annotations;
    };

    enum class TypePathKind : uint8_t { ArrayElement, NestedType, WildcardBound, TypeArgument };

    struct TypePathStep
    {
        TypePathKind kind;
        uint8_t argument = 0;
        auto operator<=>(const TypePathStep&) const = default;
    };

    using TypePath = std::vector<TypePathStep>;

    struct TypeUseAnnotation
    {
        TypePath path;
        uptr<Annotation> annotation;
    };

    struct TypeNode final : Node, Reference
    {
        TypeId type = TypeId::Invalid;
        std::vector<TypeUseAnnotation> typeAnnotations;
        TypePath leadingAnnotationPath; // Where an annotation from the declaration's modifiers applies.
    };

    struct GenericParameter final : Node, NamedDeclaration
    {
        std::vector<uptr<Annotation>> annotations;
        std::vector<uptr<TypeNode>> bounds;
    };

    struct VariableDeclarator final : Node, TypedVariable
    {
        std::vector<uptr<ArrayDimension>> dimensions;
        uptr<Expr> initializer;
    };

    struct VariableDecl : Decl
    {
        std::vector<uptr<ModifierFlag>> modifiers;
        uptr<TypeNode> declaredType;
        std::vector<uptr<VariableDeclarator>> declarators;
    };

    struct FieldDecl final : VariableDecl {};

    struct TypePattern final : Pattern, TypedVariable
    {
        std::vector<uptr<ModifierFlag>> modifiers;
        uptr<TypeNode> declaredType;
    };

    struct RecordPattern final : Pattern
    {
        uptr<TypeNode> declaredType;
        std::vector<uptr<Pattern>> components;
    };

    struct UnnamedPattern final : Pattern {};

    struct PackageDecl final : Decl
    {
        std::vector<uptr<Annotation>> annotations;
    };

    struct ModuleDirective final : Node
    {
        ustr name;
        ast::ModuleDirectiveType directiveType{};
        std::vector<ustr> targetNames;
        bool isStatic = false;
        bool isTransitive = false;
    };

    struct ModuleDecl final : Decl
    {
        std::vector<uptr<Annotation>> annotations;
        bool isOpen = false;
        std::vector<uptr<ModuleDirective>> directives;
    };

    struct CompilationUnit final : Node
    {
        ast::CompilationUnitType unitType{};
        uptr<PackageDecl> packageDecl;
        std::vector<uptr<Decl>> decls;
        uptr<ModuleDecl> moduleDecl;
        const Symbol* package = nullptr;
        const Symbol* module = nullptr;
    };

    struct ParameterDecl final : Decl, VariableType
    {
        std::vector<uptr<ModifierFlag>> modifiers;
        uptr<TypeNode> declaredType;
        std::vector<uptr<ArrayDimension>> dimensions;
        uptr<ArrayDimension> varargs;
        uptr<Expr> defaultValue;
    };

    struct ReceiverParameter final : Node
    {
        uptr<TypeNode> declaredType;
        opt<ustr> qualifier;
    };

    struct MethodDecl final : ExecutableDecl
    {
        uptr<TypeNode> writtenReturnType;
        std::vector<uptr<ArrayDimension>> returnDimensions;
        uptr<Expr> defaultValue;
    };

    struct ConstructorDecl final : ExecutableDecl
    {
        bool isCompact = false;
        TypePath resultAnnotationPath;
    };

    struct InitializerDecl final : Decl
    {
        bool isStatic = false;
        uptr<BlockStatement> body;
    };

    struct ClassDecl final : TypeDecl
    {
        std::vector<uptr<GenericParameter>> typeParameters;
        uptr<TypeNode> superClass;
        std::vector<uptr<TypeNode>> interfaces;
        std::vector<uptr<TypeNode>> permittedTypes;
    };

    struct InterfaceDecl final : TypeDecl
    {
        std::vector<uptr<GenericParameter>> typeParameters;
        std::vector<uptr<TypeNode>> superInterfaces;
        std::vector<uptr<TypeNode>> permittedTypes;
    };

    struct EnumDecl final : TypeDecl
    {
        std::vector<uptr<TypeNode>> interfaces;
    };

    struct RecordComponent final : Node, TypedVariable
    {
        std::vector<uptr<Annotation>> annotations;
        uptr<TypeNode> declaredType;
        uptr<ArrayDimension> varargs;
    };

    struct RecordDecl final : TypeDecl
    {
        std::vector<uptr<GenericParameter>> typeParameters;
        std::vector<uptr<RecordComponent>> components;
        std::vector<uptr<TypeNode>> interfaces;
    };

    struct BlockStatement final : Statement
    {
        std::vector<uptr<Statement>> statements;
        bool isSharedInitializer = false;
    };

    struct DeclStatement final : Statement
    {
        uptr<Decl> declaration;
    };

    struct ExprStatement final : Statement
    {
        uptr<Expr> expression;
    };

    struct ConstructorCallStatement final : Statement, Invocable
    {
        bool isSuper = false;
        uptr<Expr> qualifier;
        std::vector<uptr<TypeNode>> typeArguments;
        std::vector<uptr<Expr>> arguments;
    };

    struct ReturnStatement final : Statement
    {
        uptr<Expr> value;
    };

    struct IfStatement final : Statement
    {
        uptr<Expr> condition;
        uptr<Statement> thenBranch;
        uptr<Statement> elseBranch;
    };

    struct WhileStatement final : Statement
    {
        uptr<Expr> condition;
        uptr<Statement> body;
    };

    struct DoWhileStatement final : Statement
    {
        uptr<Statement> body;
        uptr<Expr> condition;
    };

    struct ForStatement final : Statement
    {
        uptr<VariableDecl> initializerDecl;
        std::vector<uptr<Expr>> initializerExprs;
        uptr<Expr> condition;
        std::vector<uptr<Expr>> updateExprs;
        uptr<Statement> body;
    };

    struct LabeledStatement final : Statement, NamedDeclaration
    {
        ustr label;
        uptr<Statement> statement;
        bool gotoTarget = false;
        opt<std::vector<SymbolId>> gotoEntryLocals;
    };

    struct BreakStatement final : JumpStatement
    {
        opt<ustr> label;
    };

    struct ContinueStatement final : JumpStatement
    {
        opt<ustr> label;
    };

    struct GotoStatement final : JumpStatement
    {
        ustr label;
    };

    struct EmptyStatement final : Statement {};

    struct SynchronizedStatement final : Statement
    {
        uptr<Expr> monitorExpr;
        uptr<BlockStatement> body;
    };

    struct CatchClause final : Node, TypedVariable
    {
        std::vector<uptr<ModifierFlag>> modifiers;
        std::vector<uptr<TypeNode>> exceptionTypes;
        uptr<BlockStatement> body;
    };

    struct TryStatement final : Statement
    {
        uptr<BlockStatement> tryBlock;
        std::vector<uptr<CatchClause>> catches;
        uptr<BlockStatement> finallyBlock;
    };

    struct ThrowStatement final : Statement
    {
        uptr<Expr> value;
    };

    struct SwitchLabel final : Node
    {
        std::vector<uptr<Expr>> caseExprs;
        std::vector<uptr<Pattern>> patterns;
        bool hasDefault = false;
        uptr<Expr> guardExpr;
    };

    struct SwitchCase final : Node
    {
        std::vector<uptr<SwitchLabel>> labels;
        std::vector<uptr<Statement>> statements;
        uptr<Expr> ruleExpr;
        uptr<Statement> ruleStatement;
    };

    struct SwitchStatement final : Statement, SwitchBody {};

    struct YieldStatement final : Statement
    {
        uptr<Expr> value;
        NodeId switchTarget = NodeId::Invalid;
    };

    struct ArithmeticExpr final : BinaryExpr
    {
        ast::ArithmeticOp op{};
    };

    struct AssignExpr final : BinaryExpr
    {
        ast::AssignOp op{};
    };

    struct UpdateExpr final : Expr
    {
        uptr<Expr> target;
        uptr<Expr> value;
        bool returnOldValue = false;
    };

    struct CompareExpr final : BinaryExpr
    {
        ast::CompareOp op{};
    };

    struct LogicalExpr final : BinaryExpr
    {
        ast::LogicalOp op{};
    };

    struct BitwiseExpr final : BinaryExpr
    {
        ast::BitwiseOp op{};
    };

    struct ShiftExpr final : BinaryExpr
    {
        ast::ShiftOp op{};
    };

    struct UnaryExpr final : Expr
    {
        ast::UnaryOp op{};
        uptr<Expr> operand;
    };

    struct ConditionalExpr final : Expr
    {
        uptr<Expr> condition;
        uptr<Expr> whenTrue;
        uptr<Expr> whenFalse;
    };

    struct NameExpr final : ValueReferenceExpr {};

    struct ParenExpr final : Expr
    {
        uptr<Expr> expression;
    };

    struct ThisExpr final : Expr
    {
        ustr qualifier;
    };

    struct SuperExpr final : Expr
    {
        ustr qualifier;
    };

    struct MemberAccessExpr final : ValueReferenceExpr
    {
        uptr<Expr> receiver;
    };

    struct ArrayAccessExpr final : Expr
    {
        uptr<Expr> arrayExpr;
        uptr<Expr> indexExpr;
    };

    struct CallExpr final : Expr, Invocable
    {
        uptr<Expr> callee;
        std::vector<uptr<TypeNode>> typeArguments;
        std::vector<uptr<Expr>> arguments;
    };

    struct NewExpr final : Expr, Invocable
    {
        struct ReferenceTypeAnnotations
        {
            bool constructor;
            uptr<TypeNode> qualifier;
            std::vector<uptr<TypeNode>> arguments;
        };

        uptr<Expr> qualifier;
        uptr<TypeNode> classType;
        std::vector<uptr<TypeNode>> typeArguments;
        std::vector<uptr<Expr>> arguments;
        opt<ReferenceTypeAnnotations> loweredReference;
        std::vector<std::size_t> argumentParameterOrder;
        std::vector<ustr> argumentDesignators;
        std::vector<TypeUseAnnotation> anonymousTypeAnnotations;
    };

    struct ArrayInitializerExpr final : Expr
    {
        std::vector<uptr<Expr>> elements;
        const Symbol* collectionConstructor = nullptr;
        const Symbol* collectionInsertion = nullptr;
        opt<jint> collectionInitialCapacity;
    };

    struct ArrayDimensionExpr final : Node
    {
        std::vector<uptr<Annotation>> annotations;
        uptr<Expr> sizeExpr;
    };

    struct NewArrayExpr final : Expr
    {
        uptr<TypeNode> elementType;
        std::vector<uptr<ArrayDimensionExpr>> dimensions;
        uptr<ArrayInitializerExpr> initializer;
    };

    struct ClassLiteralExpr final : Expr
    {
        uptr<TypeNode> literalType;
    };

    struct CastExpr final : Expr
    {
        uptr<TypeNode> castType;
        std::vector<uptr<TypeNode>> additionalBounds;
        uptr<Expr> value;
    };

    struct InstanceOfExpr final : Expr
    {
        uptr<Expr> value;
        uptr<TypeNode> testType;
        uptr<Pattern> pattern;
    };

    struct SwitchExpr final : Expr, SwitchBody {};

    struct IntExpr final : Expr
    {
        jint value{};
    };

    struct LongExpr final : Expr
    {
        jlong value{};
    };

    struct FloatExpr final : Expr
    {
        jfloat value{};
    };

    struct DoubleExpr final : Expr
    {
        jdouble value{};
    };

    struct CharExpr final : Expr
    {
        jchar value{};
    };

    struct ShortExpr final : Expr
    {
        jshort value{};
    };

    struct ByteExpr final : Expr
    {
        jbyte value{};
    };

    struct BooleanExpr final : Expr
    {
        jboolean value{};
    };

    struct StringExpr final : Expr
    {
        ustr value;
    };

    struct NullExpr final : Expr {};

    struct ConversionExpr final : Expr
    {
        ast::ConversionKind conversion{};
        uptr<Expr> value;
    };

    struct InstanceInitStatement final : Statement
    {
        const BlockStatement* initializer = nullptr;
    };

    struct UpdateValueExpr final : Expr
    {
        NodeId updateTarget = NodeId::Invalid;
    };

    struct TypeReference final : Expr, Reference {};

    struct ArrayLength final : Expr
    {
        uptr<Expr> receiver;
    };

    struct Scope
    {
        semantic::ScopeKind kind;
        semantic::ScopeId parent;
        SymbolId owner;
        bool staticContext;
        bool suppressesExceptions;
        std::vector<TypeId> caughtExceptions;
        std::vector<TypeId> thrownExceptions;
    };

    // Node symbol pointers refer to records owned by this result.
    struct SymbolicAST
    {
        std::map<Path, CompilationUnit> units;
        std::unordered_map<SymbolId, Symbol> symbols;
        semantic::TypeTable types;
        std::unordered_map<semantic::ScopeId, Scope> scopes;
        LangLevel targetLevel = LangLevel::Eight;
    };
}

#endif // CPPJAVAC_SYMBOLICAST_H
