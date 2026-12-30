//
// Created by NHCM on 2026/11/23.
//

#ifndef JAVACOMPILER_PARSER_H
#define JAVACOMPILER_PARSER_H

#include <functional>
#include <utility>
#include <vector>

#include "ParserException.h"
#include "ParserUtil.h"
#include "../astdefs/ASTDef.h"
#include "main/ast/astdefs/Declarations.h"
#include "main/ast/astdefs/Expressions.h"
#include "main/core/def/Extension.h"
#include "main/lexer/LexerDef.h"

namespace javac::ast
{
    namespace parser_detail
    {
        struct RestoreCastLambda
        {
            bool& flag;
            bool previous;

            ~RestoreCastLambda()
            {
                flag = previous;
            }
        };
    }

    struct ParserResult
    {
        CompilationUnit compilationUnit;
        std::vector<ParsingError> errors;
    };

    /**
     * Class that parse a valid stream of tokens and generate AST tree
     */
    class Parser
    {
        const Path filePath;
        lex::TokenStream inputStream;
        const std::set<JavacExtension> extensions;
        const LangLevel sourceLangLevel;

        CompilationUnit compilationUnit = {};
        std::vector<ParsingError> errors;


        static CompilationUnitType decideType(const Path& filePath);

        // index which point to current unread-unconsumed token
        size_t tokenPointer = 0;
        opt<std::pair<std::size_t, lex::Token>> typeCloseRemainder;
        bool allowCastLambda = true;






        // === basic tools ===

        // Returns the reference of token stream
        [[nodiscard]]
        const std::vector<lex::Token>& tokens() const;

        // Return if an extension is enabled
        [[nodiscard]]
        bool extensionEnabled(JavacExtension extension) const;

        // Return true if current token is '@' and next token is not "interface" keyword
        [[nodiscard]]
        bool canBeAnnotation() const;

        // Return true if current lang level is equal ot greater than the target lang level
        [[nodiscard]]
        bool langLevelMeet(LangLevel targetLangLevel) const;
        [[nodiscard]]
        bool allowUnnamedVariables() const;

        /**
         * Read token at X offset
         * Invoke without arg to get current token
         * @param offset offset of tokenPointer
         * @return token read
         */
        [[nodiscard]]
        const lex::Token& peek(size_t offset = 0) const;
        // consume current token and make pointer+1
        // Returns the current token (not next)
        const lex::Token& advance();
        // Return true if current pointer reached EOF
        [[nodiscard]]
        bool isAtEnd() const;

        // Return true if current token match the given symbol
        [[nodiscard]]
        bool checkSymbol(lex::SymbolType type) const;
        // If current token match the given symbol, return true and advance, otherwise return false
        bool matchSymbol(lex::SymbolType type);

        /**
         * If current token match the given symbol, return the current token and advance, otherwise throw exception
         * @throw ParsingError if the current token does not match the given type
         * @param type symbol type that needs to be matched
         * @return expected token
         */
        const lex::Token& expectSymbol(lex::SymbolType type);
        const lex::Token& expectClosingBrace();
        /**
         * Consume one closing angle bracket in a generic type.
         * If the current token starts with '>' and contains more characters,
         * leave the remaining symbol at the cursor.
         * @throw ParsingError if the current token cannot provide a closing angle bracket
         */
        void expectTypeClose();
        enum class RecoveryContext
        {
            TopLevel,
            Header,
            ModuleDirective,
            TypeMember,
            Statement,
            CatchClause,
            SwitchGroup
        };

        // Skip the failed declaration or statement and resume at the next boundary.
        void recover(size_t start, RecoveryContext context, const ParsingError* error = nullptr);
        bool canStartRecoveryUnit(RecoveryContext context);

        template<typename Check>
        bool lookAhead(Check check)
        {
            const auto savedPointer = tokenPointer;
            const auto savedRemainder = typeCloseRemainder;
            const auto savedErrors = errors.size();
            bool matched = false;
            try
            {
                matched = check();
            }
            catch (const ParsingError&)
            {
                // A shared prefix can belong to a different production.
            }
            tokenPointer = savedPointer;
            typeCloseRemainder.reset();
            if (savedRemainder)
            {
                typeCloseRemainder.emplace(*savedRemainder);
            }
            while (errors.size() > savedErrors)
            {
                errors.pop_back();
            }
            return matched;
        }

        // Return the source range from the first token through the last consumed token.
        [[nodiscard]] SourceRange rangeFrom(size_t start) const;
        ustr parseQualifiedName();

        // Return true if current token is a keyword
        [[nodiscard]]
        bool checkKeyword() const;
        // Return true if current token match the given keyword
        [[nodiscard]]
        bool checkKeyword(const JavaKeyword& keyword) const;
        // If current token match the given keyword, return true and advance, otherwise return false
        bool matchKeyword(const JavaKeyword& keyword);
        /**
         * If current token match the given keyword, return the current token and advance, otherwise throw exception
         * @throw ParsingError if the current token does not match the given keyword
         * @param keyword keyword that needs to be matched
         * @return expected token
         */
        const lex::Token& expectKeyword(const JavaKeyword& keyword);

        // Return true if current token is an identifier
        [[nodiscard]]
        bool checkIdentifier() const;
        bool startsNewExpression(size_t offset = 0);
        // If current token is an identifier, return true and advance, otherwise return false
        bool matchIdentifier();
        /**
          * If current token is an identifier, return the current token and advance, otherwise throw exception
          * @throw ParsingError if the current token is not an identifier
          * @return expected token
          */
        const lex::Token& expectIdentifier();






        // === Decl ===

        /**
         * Try parse a package declaration start from keyword "package"
         * @throw ParsingError if any exception occurred during parsing
         * @param annotations if there is any annotation need to be passed to the declaration
         * @return the constructed package declaration
         */
        PackageDecl parsePackageDecl(std::vector<Annotation> annotations = {});
        /**
         * Try parse an import declaration start from keyword "import"
         * @throw ParsingError if any exception occurred during parsing
         * @return the constructed import declaration
         */
        ImportDecl parseImportDecl();

        ClassDecl parseClassDecl(std::vector<ModifierFlag> modifiers, jcutils::ClassDeclContext context);
        [[nodiscard]] bool checkTypeDecl() const;
        uptr<TypeDecl> parseTypeDecl(std::vector<ModifierFlag> modifiers, jcutils::ClassDeclContext context);
        InterfaceDecl parseInterfaceDecl(std::vector<ModifierFlag> modifiers, jcutils::ClassDeclContext context);
        AnnotationDecl parseAnnotationDecl(std::vector<ModifierFlag> modifiers, jcutils::ClassDeclContext context);
        EnumDecl parseEnumDecl(std::vector<ModifierFlag> modifiers, jcutils::ClassDeclContext context);
        void synthesizeRecord(RecordDecl& decl, const std::vector<size_t>& typeStarts);
        RecordDecl parseRecordDecl(std::vector<ModifierFlag> modifiers);
        std::vector<TypeNode> parseTypeList(ParserExceptionType invalidType, lex::SymbolType separator = lex::SymbolType::Comma);
        void parseTypeMembers(std::vector<uptr<Decl>>& members, ustr_view className,
            jcutils::ClassDeclContext classContext, jcutils::MethodDeclContext methodContext);
        void parseTypeBody(std::vector<uptr<Decl>>& members, ustr_view className,
            jcutils::ClassDeclContext classContext, jcutils::MethodDeclContext methodContext);
        /**
         * Try parse class members within class
         * @throws ParsingError if failed to parse any class member
         * @param className name of the enclosing class
         * @param classContext current class context provided to member parsing
         * @param methodContext context for methods declared in the class body
         * @return The parsed type, field, method, constructor or initializer
         */
        uptr<Decl> parseNormalClassMember(ustr_view className,
            jcutils::ClassDeclContext classContext, jcutils::MethodDeclContext methodContext,
            std::vector<ModifierFlag> modifiers = {});

        /**
         * Parse a field declaration after its type and first name have been consumed
         * This function will consume the semicolon at the end
         * @throws ParsingError if the field declaration or its initializer is invalid
         * @param modifiers parsed keyword modifiers and annotations
         * @param context context of the body containing the field declaration
         * @param type parsed type shared by all declarators
         * @param firstName token of the first field name
         * @return parsed field declaration
         */
        FieldDecl parseFieldDecl(std::vector<ModifierFlag> modifiers, jcutils::ClassDeclContext context,
            TypeNode type, const lex::Token& firstName);

        /**
         * Parse a local variable declaration with one or more declarators
         * @throws ParsingError if failed to parse the variable declaration
         * @param modifiers already parsed modifiers and annotations, or empty to parse them from the input
         * @param consumeSemiColon whether to consume the semicolon at the end
         * @param context syntactic context of the declaration
         * @return parsed variable declaration
         */
        bool checkStructureBinding(bool enhancedFor = false);
        VariableDecl parseVariableDecl(std::vector<ModifierFlag> modifiers = {},
            bool consumeSemiColon = true,
            jcutils::VariableDeclContext context = jcutils::VariableDeclContext::Local);

        // Method declaration
        bool checkTypeAlias();
        uptr<TypeAliasDecl> parseTypeAlias();
        uptr<InitializerDecl> parseInitializerDecl();
        MethodDecl parseMethodDecl(std::vector<ModifierFlag> modifiers, jcutils::MethodDeclContext context,
            std::vector<GenericParameter> typeParameters, TypeNode returnType, const lex::Token& returnTypeStart,
            const lex::Token& name);
        ConstructorDecl parseConstructorDecl(std::vector<ModifierFlag> modifiers, jcutils::ClassDeclContext context,
            std::vector<GenericParameter> typeParameters, const lex::Token& name, bool compact = false);
        /**
         * Parse parameters declaration in the parenthesis of a method declaration
         * Expect that a '(' token has been consumed. This function will consume a ')' token at the end
         * @throws ParsingError if failed to parse parameters
         * @return parsed method parameters
         */
        std::vector<uptr<ParameterDecl>> parseMethodParameters(
            opt<ReceiverParameter>* receiver = nullptr, bool lambda = false);

        // ======







        // === Expr ===

        /**
         * Try parse annotations, will consume an '@' symbol token
         * @return a vector of parsed annotations or empty if nothing parsed
         */
        std::vector<Annotation> parseAnnotations();
        Annotation parseAnnotation();

        // Element value (value in annotation value or method default value)
        /**
         * Parse value for both the value fit in annotation declaration and method default value declaration
         * @return parsed expression for the value
         */
        uptr<Expr> parseElementValue();
        /**
         * Parse an array initializer for annotation value starting at '{'
         * @return pointer of an ArrayInitializerExpr
         */
        uptr<Expr> parseElementArray();
        uptr<Expr> parseElementExpr();

        /**
         * Treat current token as basic literal (string, int, etc) and try to parse it
         * @throw ParsingError if the token is not a valid basic literal
         * @return parsed basic literal
         */
        uptr<Expr> parseBasicLiteral(bool negative = false);
         /**
         * Try to parse until construct a valid class literal (XXX.class) and return it
         * @throw ParsingError if there is no class literal to parse start from now
         * @return parsed class literal
         */
        uptr<ClassLiteralExpr> parseClassLiteral();

        /**
         * Parse one statement expression: an assignment, an increment or decrement,
         * a method invocation, or a class instance creation expression.
         * Leave the following semicolon, comma or right parenthesis for the caller.
         * @throws ParsingError if the expression is invalid or cannot be used as a statement
         * @return parsed expression
         */
        uptr<Expr> parseStatementExpression();
        uptr<Expr> parseVariableInitializer();

        /**
         * A value which can be confirmed during compile time
         * Such as a literal, enum constant, static final value or constant expression
         * @return parsed expression
         */
        uptr<Expr> parseConstantValue();
        [[nodiscard]] bool checkLambda() const;
        [[nodiscard]] bool checkCast();
        [[nodiscard]] bool checkClassLiteral() const;
        /**
        * A value represented by expression, literally can be anything
        * @return parsed expression
        */
        uptr<Expr> parseValue();

        uptr<Expr> parseBinaryExpr();

        uptr<Expr> parseUnaryExpr();

        uptr<Expr> parseArithmeticExpr();
        uptr<Expr> parseMultiplicativeExpr();
        uptr<Expr> parseArithmeticOperand(bool constructorQualifier = false);

        uptr<IncDecExpr> parseIncDecExpr(uptr<Expr> value = nullptr);
        uptr<Expr> parseAssignExpr(bool allowLambda = true);
        uptr<Expr> parseConditionalOperand(bool allowLambda = true);
        uptr<Expr> parseCompareExpr();
        uptr<Expr> parseRelationalExpr();
        uptr<Expr> parseLogicalAndExpr();
        uptr<Expr> parseBitwiseExpr();
        uptr<Expr> parseBitwiseXorExpr();
        uptr<Expr> parseBitwiseAndExpr();
        uptr<Expr> parseShiftExpr();

        uptr<ConditionalExpr> parseConditionalExpr(uptr<Expr> condition, bool allowLambda);

        /**
         * Parse current token as a identifier
         * @return parsed name expression
         */
        uptr<NameExpr> parseNameExpr();
        /**
         * Parse an expression quoted with (), current token is expected to be '('.
         * It is required to have a value within the parenthesis
         * @throw ParsingError if there is nothing inside the parenthesis
         * @return parsed parenthesis expression
         */
        uptr<ParenExpr> parseParenExpr();
        /**
         * Parse a this expression by consuming the current 'this' token.
         * @param qualifier enclosing type name already parsed by the caller, or empty for bare this
         * @return parsed this expression
         */
        uptr<ThisExpr> parseThisExpr(ustr qualifier = {});
        /**
         * Parse a super reference by consuming the current 'super' token.
         * @param qualifier type name already parsed by the caller, or empty for bare super
         * @return parsed super reference
         */
        uptr<SuperExpr> parseSuperExpr(ustr qualifier = {});
        /**
         * Parse a member access expression after its receiver has been parsed.
         * By calling this function, current token is expected to be at '.'.
         * @param receiver resolved owner reference, such as a ThisExpr / NameExpr etc
         * @return parsed member access expression
         */
        uptr<MemberAccessExpr> parseMemberAccessExpr(uptr<Expr> receiver);
        /**
         * Parse an array access expression when its reference is resolved already.
         * By calling this function, current token is expected to be at '['.
         * @param arrayExpr resolved array reference, such as a NameExpr / MemberAccessExpr etc
         * @return parsed array access expression
         */
        uptr<ArrayAccessExpr> parseArrayAccessExpr(uptr<Expr> arrayExpr);
        /**
         * Parse a method call expression when its callee and generics are resolved already.
         * By calling this function, current token is expected to be at '('.
         * @param callee resolved callee, such as a NameExpr / MemberAccessExpr etc
         * @param typeArguments resolved generic specified for this call
         * @return parsed call expression
         */
        uptr<CallExpr> parseCallExpr(uptr<Expr> callee, std::vector<TypeNode> typeArguments = {});
        /**
         * Parse a new expression when its qualifier is resolved already.
         * The current token must be 'new'. For a qualified creation such as outer.new Inner(),
         * the caller consumes the qualifier and the dot first.
         * @throw ParsingError if the class being initialized have invalid generic or invalid type
         * @param qualifier parsed enclosing instance expression, or nullptr for an unqualified creation
         * @return parsed class instance creation expression
         */
        uptr<NewExpr> parseNewExpr(uptr<Expr> qualifier);
        uptr<ArrayInitializerExpr> parseArrayInitializerExpr();
        uptr<ArrayDimensionExpr> parseArrayDimensionExpr(std::vector<Annotation> annotations = {});
        /**
         * Parse an array creation expression starting at 'new'.
         * Consume the element type, annotated or unannotated dimensions, and any initializer.
         * @throws ParsingError if the element type, dimensions or initializer are invalid
         * @return parsed array creation expression
         */
        uptr<NewArrayExpr> parseNewArrayExpr();
        uptr<CastExpr> parseCastExpr();
        TypeNode parseCastType(std::vector<TypeNode>& additionalBounds);
        /**
         * Parse 'instanceof' and its type or pattern, leaving the following token for the caller.
         * @param value parsed left operand
         * @throws ParsingError if the type or pattern is invalid
         * @return parsed instanceof expression
         */
        uptr<InstanceOfExpr> parseInstanceOfExpr(uptr<Expr> value);
        uptr<Pattern> parseInstanceOfPattern(opt<TypeNode>* testType = nullptr, bool component = true);
        /**
         * Parse a lambda starting at its parameter name or opening parenthesis.
         * The caller identifies the lambda before calling this function.
         * @throws ParsingError if the parameters, arrow or body are invalid
         * @return parsed lambda with either an expression body or a block body
         */
        uptr<LambdaExpr> parseLambdaExpr();
        /**
         * Parse a method reference starting at '::', after its qualifier has been parsed.
         * Supply exactly one of the expression qualifier and the type qualifier.
         * @param exprQualifier parsed expression or unresolved name before '::'
         * @param typeQualifier parsed type before '::'
         * @throws ParsingError if the qualifier, type arguments or target are invalid
         * @return parsed method or constructor reference
         */
        uptr<MethodRefExpr> parseMethodRefExpr(uptr<Expr> exprQualifier,
            opt<TypeNode> typeQualifier = std::nullopt);
        /**
         * Parse a switch expression starting at 'switch', including its selector and cases.
         * Consume the closing brace of the switch body.
         * @throws ParsingError if the selector or switch body is invalid
         * @return parsed switch expression
         */
        uptr<SwitchExpr> parseSwitchExpr();


        // ======







        // === Statement ===

        uptr<ExprStatement> parseExprStatement();
        uptr<DeclStatement> parseVarDeclStatement();
        uptr<ConstructorCallStatement> parseConstructorCallStatement();
        bool parseConstructorCallPrefix(ConstructorCallStatement& statement);
        [[nodiscard]] bool checkVariableDecl();
        std::vector<uptr<Expr>> parseArguments();
        std::vector<TypeNode> parseExplicitTypeArgs();

        /**
         * Parse code block start with '{' and end with '}'
         * @throw ParsingError if the block is invalid
         * @return parsed block statement
         */
        uptr<BlockStatement> parseBlock(bool constructorBody = false);
        /**
       * Parse a single code statement
       * @throw ParsingError if the statement is invalid
       * @return parsed statement
       */
        uptr<Statement> parseStatement(jcutils::StatementContext context);

        uptr<ReturnStatement> parseReturnStatement();
        uptr<IfStatement> parseIfStatement();
        uptr<WhileStatement> parseWhileStatement();
        uptr<DoWhileStatement> parseDoWhileStatement();
        uptr<ForStatement> parseForStatement();
        uptr<EnhancedForStatement> parseEnhancedForStatement();

        uptr<SwitchStatement> parseSwitchStatement();
        std::vector<SwitchCase> parseSwitchCases(SourceRange& range, bool expression = false);

        uptr<ThrowStatement> parseThrowStatement();
        uptr<LabeledStatement> parseLabeledStatement();
        uptr<ContinueStatement> parseContinueStatement();
        // This one is for extension
        uptr<GotoStatement> parseGotoStatement();
        uptr<AssertStatement> parseAssertStatement();
        uptr<BreakStatement> parseBreakStatement();

        uptr<SynchronizedStatement> parseSynchronizedStatement();

        uptr<TryStatement> parseTryStatement();
        TryResource parseTryResource();

        uptr<YieldStatement> parseYieldStatement();

        // ======







        // === Other syntax and compilation units ===

        /**
         * Parse a TypeNode if you are sure that from this token it is going to be a type specification.
         * Will auto proces annotations at the front.
         * With array parsing enabled, a supplied varargs parameter records a trailing annotated or bare ellipsis.
         * @param allowArray whether to consume trailing array dimensions or varargs. If false, leaves them and their annotations for the caller.
         * @return TypeNode parsed
         */
        TypeNode parseTypeNode(std::vector<Annotation> annotations = {},
            opt<ArrayDimension>* varargs = nullptr,
            bool allowDiamond = false, bool allowArray = true);

        /**
         * Parse a vector of ArrayDimension for type specification
         * Annotations are automatically process, include the prefix one
         * @return parsed ArrayDimensions or empty if nothing parsed
         */
        std::vector<ArrayDimension> parseArrayDimension(bool allowAnnotation = true,
            opt<ArrayDimension>* varargs = nullptr);

        // Parse TypeArg defined within <...>, Like "String" in "List<String>"
        // It must be specific type or unbound, not for class generic parameter declaration
        // By invoking this method, a Left angle bracket should be consumed, and this method won't consume the Right angle bracket
        std::vector<TypeArg> parseTypeArgs();

        std::vector<ModifierFlag> parseModifierFlags();
        AnnotationArg parseAnnotationArg();
        SwitchLabel parseSwitchLabel();

        /**
         * Parse generic parameters for class declaration or method declaration
         * Like "<T extends X>"
         * @return parsed GenericParameters
         */
        std::vector<GenericParameter> parseGenericParameters();

        CatchClause parseCatchClause();





        void parseOrdinary();
        void parseModular();
        std::vector<ImportDecl> parseImports(bool misplaced = false);
        ModuleDirective parseModuleDirective();

        void checkModifierConflicts(const std::vector<ModifierFlag>& modifiers, jcutils::ModifierDeclaration declaration);
        static void attachTypeAnnotations(TypeNode& type, std::vector<ModifierFlag>& modifiers);

        void noticeError(ParsingError error);
        [[nodiscard]] std::vector<lex::Token> tokensInRange(const SourceRange& range) const;

    public:
        /**
         * @throws ParsingError if the given token stream contains invalid tokens
         * @param inputStream Token streams which contains no invalid tokens
         * @param filePath path of source file
         */
        Parser(lex::TokenStream inputStream, Path filePath,
            std::set<JavacExtension> extensions = {}, LangLevel sourceLangLevel = LangLevel::Eight);

        ParserResult parse(std::function<void(ParsingError& error)>* errorCallback);
    };

} // javac::ast

#endif //JAVACOMPILER_PARSER_H
