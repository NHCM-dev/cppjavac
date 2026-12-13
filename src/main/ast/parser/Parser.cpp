//
// Created by NHCM on 2026/11/23.
//

#include "Parser.h"

#include "ParserException.h"
#include "ParserUtil.h"
#include "main/util/DataUtil.h"

namespace javac::ast
{
    using lex::SymbolType;
    using lex::Token;
    using lex::TokenStream;
    using lex::TokenType;

    Parser::Parser(TokenStream inputStream, Path filePath, std::set<JavacExtension> extensions, LangLevel sourceLangLevel)
    : filePath(smove(filePath)), inputStream(smove(inputStream)),
    extensions(smove(extensions)), sourceLangLevel(sourceLangLevel)
    {
        if (!this->inputStream.invalidTokens.empty())
        {
            std::vector<Token> invalidTokens;
            for (const auto& token : this->inputStream.invalidTokens)
            {
                invalidTokens.push_back(*token);
            }
            const SourceRange range = invalidTokens.front().range;
            throw ParsingError(ParserExceptionType::InvalidTokenStream, ParserErrorFormat::InvalidTokenStream,
                range, smove(invalidTokens));
        }

        auto& tokens = this->inputStream.tokens;
        if (tokens.empty() || tokens.back().tokenType != TokenType::EndOfFile)
        {
            Token eof{};
            eof.tokenType = TokenType::EndOfFile;
            if (!tokens.empty())
            {
                const auto end = tokens.back().range.end;
                eof.range = SourceRange{end, end};
            }
            tokens.push_back(smove(eof));
        }
        jcutils::removeIf(tokens, [](const Token& token)
        {
            return token.tokenType == TokenType::LineComment
                || token.tokenType == TokenType::BlockComment
                || token.tokenType == TokenType::JavadocComment
                || token.tokenType == TokenType::NewLine
                || token.tokenType == TokenType::Whitespace;
        });
    }

    ParserResult Parser::parse(std::function<void(ParsingError& error)>* errorCallback)
    {
        compilationUnit = {};
        errors.clear();
        tokenPointer = 0;
        typeCloseRemainder.reset();
        compilationUnit.unitType = decideType(filePath);
        this->callback = errorCallback;

        try
        {
            if (compilationUnit.unitType == CompilationUnitType::Modular)
            {
                parseModular();
            }
            else
            {
                parseOrdinary();
            }
        }
        catch (const ParsingError& error)
        {
            noticeError(error);
        }
        compilationUnit.range = SourceRange{SourceLocation{}, tokens().back().range.end};
        ParserResult result;
        result.compilationUnit = smove(compilationUnit);
        result.errors = smove(errors);
        return result;
    }

    void Parser::parseOrdinary()
    {
        if (lookAhead([this]
        {
            parseAnnotations();
            return checkKeyword(PACKAGE);
        }))
        {
            const auto start = tokenPointer;
            try
            {
                auto annotations = parseAnnotations();
                compilationUnit.packageDecl = parsePackageDecl(smove(annotations));
            }
            catch (const ParsingError& error)
            {
                noticeError(error);
                recover(start, RecoveryContext::Header, &error);
            }
        }

        parseImports();

        // A compact source file has a member outside any explicit type body.
        const bool compact = !compilationUnit.packageDecl && langLevelMeet(LangLevel::TwentyFive) && lookAhead([this]
        {
            while (!isAtEnd())
            {
                if (matchSymbol(SymbolType::Semicolon))
                {
                    continue;
                }
                parseModifierFlags();
                if (!checkTypeDecl())
                {
                    return checkVariableDecl() || checkKeyword(VOID) || checkSymbol(SymbolType::LAngleBracket);
                }
                recover(tokenPointer, RecoveryContext::TopLevel);
            }
            return false;
        });

        bool hasMethod = false;
        while (!isAtEnd())
        {
            if (checkKeyword(IMPORT))
            {
                parseImports(true);
                continue;
            }

            const auto start = tokenPointer;
            if (matchSymbol(SymbolType::Semicolon))
            {
                continue;
            }
            try
            {
                auto modifiers = parseModifierFlags();
                uptr<Decl> decl = compact
                    ? parseNormalClassMember({}, jcutils::ClassDeclContext::Compact,
                        jcutils::MethodDeclContext::Normal, smove(modifiers))
                    : parseTypeDecl(smove(modifiers), jcutils::ClassDeclContext::TopLevel);
                hasMethod |= dynamic_cast<const MethodDecl*>(decl.get()) != nullptr;
                decl->range = rangeFrom(start);
                compilationUnit.decls.push_back(smove(decl));
            }
            catch (const ParsingError& error)
            {
                noticeError(error);
                recover(start, RecoveryContext::TopLevel, &error);
            }
        }

        if (compact)
        {
            compilationUnit.unitType = CompilationUnitType::Compact;
            if (!hasMethod && errors.empty())
            {
                throw ParsingError(ParserExceptionType::InvalidTypeDeclaration,
                    ParserErrorFormat::CompactUnitRequiresMethod, peek());
            }
        }
    }

    void Parser::parseModular()
    {
        if (!langLevelMeet(LangLevel::Nine))
        {
            throw ParsingError(ParserExceptionType::InvalidTypeDeclaration,
                ParserErrorFormat::ModuleRequiresJava9, peek());
        }
        parseImports();

        const auto start = tokenPointer;
        ModuleDecl decl;
        decl.annotations = parseAnnotations();
        decl.isOpen = matchKeyword(OPEN);
        expectKeyword(MODULE);
        decl.name = parseQualifiedName();
        expectSymbol(SymbolType::LBrace);
        while (!isAtEnd() && !checkSymbol(SymbolType::RBrace))
        {
            const auto directiveStart = tokenPointer;
            try
            {
                decl.directives.push_back(parseModuleDirective());
            }
            catch (const ParsingError& error)
            {
                noticeError(error);
                recover(directiveStart, RecoveryContext::ModuleDirective, &error);
            }
        }
        expectSymbol(SymbolType::RBrace);
        decl.range = rangeFrom(start);
        compilationUnit.moduleDecl = smove(decl);
        if (!isAtEnd())
        {
            throw ParsingError(ParserExceptionType::InvalidTypeDeclaration,
                ParserErrorFormat::ExpectEndOfModuleSource, peek());
        }
    }

    void Parser::parseImports(bool misplaced)
    {
        while (checkKeyword(IMPORT))
        {
            const auto start = tokenPointer;
            try
            {
                auto decl = parseImportDecl();
                if (misplaced)
                {
                    noticeError(ParsingError(ParserExceptionType::MisplacedImport, ParserErrorFormat::MisplacedImport, decl.range));
                }
                else
                {
                    compilationUnit.importDecls.push_back(smove(decl));
                }
            }
            catch (const ParsingError& error)
            {
                noticeError(error);
                recover(start, RecoveryContext::Header, &error);
            }
        }
    }

    ModuleDirective Parser::parseModuleDirective()
    {
        const auto start = tokenPointer;
        ModuleDirective directive;
        const JavaKeyword* targetKeyword = nullptr;
        if (matchKeyword(REQUIRES))
        {
            directive.directiveType = ModuleDirectiveType::Requires;
            opt<Token> staticModifier;
            opt<Token> transitiveModifier;
            // 'transitive' can also be the first part of the module name.
            while (checkKeyword(STATIC) || (checkKeyword(TRANSITIVE)
                && (peek(1).canBeIdentifier || peek(1).keyword == STATIC)))
            {
                const auto& modifier = advance();
                auto& seen = modifier.keyword == STATIC ? staticModifier : transitiveModifier;
                if (seen)
                {
                    throw ParsingError(ParserExceptionType::DuplicateModifier,
                        ParserErrorFormat::DuplicateModifier, modifier.range, {*seen, modifier});
                }
                seen.emplace(modifier);
            }
            directive.isStatic = staticModifier.has_value();
            directive.isTransitive = transitiveModifier.has_value();
        }
        else if (matchKeyword(EXPORTS))
        {
            directive.directiveType = ModuleDirectiveType::Exports;
            targetKeyword = &TO;
        }
        else if (matchKeyword(OPENS))
        {
            directive.directiveType = ModuleDirectiveType::Opens;
            targetKeyword = &TO;
        }
        else if (matchKeyword(USES))
        {
            directive.directiveType = ModuleDirectiveType::Uses;
        }
        else if (matchKeyword(PROVIDES))
        {
            directive.directiveType = ModuleDirectiveType::Provides;
            targetKeyword = &WITH;
        }
        else
        {
            throw ParsingError(ParserExceptionType::InvalidModuleDirective,
                ParserErrorFormat::InvalidModuleDirective, peek());
        }

        directive.name = parseQualifiedName();
        if (targetKeyword == &WITH)
        {
            expectKeyword(WITH);
        }
        if (targetKeyword == &WITH || (targetKeyword && matchKeyword(*targetKeyword)))
        {
            do
            {
                directive.targetNames.push_back(parseQualifiedName());
            } while (matchSymbol(SymbolType::Comma));
        }
        expectSymbol(SymbolType::Semicolon);
        directive.range = rangeFrom(start);
        return directive;
    }

    TypeNode Parser::parseTypeNode(std::vector<Annotation> leadingAnnotations,
        opt<ArrayDimension>* varargs, bool allowDiamond, bool allowArray)
    {
        const auto start = tokenPointer;
        TypeNode node;
        SourceRange range = leadingAnnotations.empty() ? peek().range : *leadingAnnotations.front().range;
        const auto finishType = [this, &node, &range, start, varargs, allowArray]() -> TypeNode
        {
            range.end = rangeFrom(start).end;
            node.range = range;
            if (!allowArray)
            {
                return smove(node);
            }

            std::vector<ArrayDimension> dimensions = parseArrayDimension(true, varargs);
            if (dimensions.empty())
            {
                return smove(node);
            }

            TypeNode array;
            array.objectType = ObjectType::Array;
            array.elementType = makeUniq<TypeNode>(smove(node));
            array.dimensions = smove(dimensions);
            array.range = SourceRange{range.begin, array.dimensions.back().range->end};
            return array;
        };

        const auto settlePrimitive = [&node, &finishType](PrimitiveType type)
        {
            node.objectType = ObjectType::Primitive;
            node.primitiveType = type;
            return finishType();
        };

        node.annotations = leadingAnnotations.empty() ? parseAnnotations() : smove(leadingAnnotations);

        if (matchKeyword(VOID))
        {
            node.objectType = ObjectType::Void;
            range.end = rangeFrom(start).end;
            node.range = range;
            return node;
        }

        if (checkKeyword())
        {
            opt<PrimitiveType> primitive = primitiveTypeFromKeyword(peek().keyword.value());
            if (primitive)
            {
                advance();
                return settlePrimitive(primitive.value());
            }
            if (!peek().canBeIdentifier)
            {
                throw ParsingError(ParserExceptionType::KeywordInTypeSpecification,
                    ParserErrorFormat::KeywordInTypeSpecification, peek(), {peek()});
            }
        }

        std::vector<Annotation> annotations = smove(node.annotations);
        do
        {
            const auto partStart = tokenPointer;
            TypeNamePart namePart;
            namePart.annotations = smove(annotations);
            namePart.name = expectIdentifier().content;

            if (matchSymbol(SymbolType::LAngleBracket))
            {
                node.objectType = ObjectType::GenericClass;
                if (allowDiamond && checkSymbol(SymbolType::RAngleBracket)
                    && peek(1).symbol == SymbolType::LParen)
                {
                    advance();
                    namePart.diamond = true;
                    namePart.range = rangeFrom(partStart);
                    if (!namePart.annotations.empty())
                    {
                        namePart.range->begin = namePart.annotations.front().range->begin;
                    }
                    node.nameParts.push_back(smove(namePart));
                    return finishType();
                }
                namePart.typeArguments = parseTypeArgs();
                expectTypeClose();
            }

            namePart.range = rangeFrom(partStart);
            if (!namePart.annotations.empty())
            {
                namePart.range->begin = namePart.annotations.front().range->begin;
            }
            node.nameParts.push_back(smove(namePart));
            if (!matchSymbol(SymbolType::Dot))
            {
                break;
            }
            annotations = parseAnnotations();
        } while (true);

        return finishType();
    }

    void Parser::attachTypeAnnotations(TypeNode& type, std::vector<ModifierFlag>& modifiers)
    {
        if (modifiers.empty())
        {
            return;
        }

        const auto begin = modifiers.front().range->begin;
        TypeNode& baseType = type.objectType == ObjectType::Array ? *type.elementType : type;
        auto& annotations = jcutils::isActualClass(baseType) ? baseType.nameParts.front().annotations : baseType.annotations;
        std::vector<Annotation> leadingAnnotations;
        for (auto& modifier : modifiers)
        {
            leadingAnnotations.push_back(smove(*modifier.annotation));
        }
        for (auto& annotation : annotations)
        {
            leadingAnnotations.push_back(smove(annotation));
        }
        annotations = smove(leadingAnnotations);
        if (jcutils::isActualClass(baseType))
        {
            baseType.nameParts.front().range->begin = begin;
        }
        baseType.range->begin = begin;
        type.range->begin = begin;
    }

    std::vector<ArrayDimension> Parser::parseArrayDimension(bool allowAnnotation,
        opt<ArrayDimension>* varargs)
    {
        std::vector<ArrayDimension> dimensions;
        while (checkSymbol(SymbolType::LBracket) || canBeAnnotation()
            || (varargs && checkSymbol(SymbolType::Ellipsis)))
        {
            if (!allowAnnotation && canBeAnnotation())
            {
                throw ParsingError(ParserExceptionType::AnnotationInArrayDimension,
                    ParserErrorFormat::AnnotationInArrayDimension, peek());
            }

            const auto start = tokenPointer;
            ArrayDimension dimension;
            dimension.annotations = parseAnnotations();
            if (varargs && matchSymbol(SymbolType::Ellipsis))
            {
                dimension.range = rangeFrom(start);
                *varargs = smove(dimension);
                break;
            }
            expectSymbol(SymbolType::LBracket);
            expectSymbol(SymbolType::RBracket);
            dimension.range = rangeFrom(start);
            dimensions.push_back(smove(dimension));
        }
        return dimensions;
    }

    std::vector<TypeArg> Parser::parseTypeArgs()
    {
        std::vector<TypeArg> typeArgs = {};
        do
        {
            const auto start = tokenPointer;
            TypeArg arg;
            std::vector<Annotation> pendingAnnotations = parseAnnotations();
            if (matchSymbol(SymbolType::Question))
            {
                arg.annotations = smove(pendingAnnotations);
                if (matchKeyword(EXTENDS))
                {
                    arg.genericType = GenericType::Extends;
                    arg.type = makeUniq<TypeNode>(parseTypeNode());
                    if (!jcutils::canGeneric(*arg.type))
                    {
                        throw ParsingError(ParserExceptionType::CannotExtendsTo,
                            ParserErrorFormat::CannotExtendsTo, arg.type->range);
                    }
                    arg.range = rangeFrom(start);
                    typeArgs.push_back(smove(arg));
                    continue;
                }
                if (matchKeyword(SUPER))
                {
                    arg.genericType = GenericType::Super;
                    arg.type = makeUniq<TypeNode>(parseTypeNode());
                    if (!jcutils::canGeneric(*arg.type))
                    {
                        throw ParsingError(ParserExceptionType::CannotBeSuper,
                            ParserErrorFormat::CannotBeSuper, arg.type->range);
                    }
                    arg.range = rangeFrom(start);
                    typeArgs.push_back(smove(arg));
                    continue;
                }
                arg.genericType = GenericType::Unbounded;
                arg.range = rangeFrom(start);
                typeArgs.push_back(smove(arg));
                continue;
            }
            arg.genericType = GenericType::Exact;
            arg.type = makeUniq<TypeNode>(parseTypeNode(smove(pendingAnnotations)));
            if (!jcutils::canGeneric(*arg.type))
            {
                throw ParsingError(ParserExceptionType::InvalidExactGeneric,
                    ParserErrorFormat::InvalidExactGeneric, arg.type->range);
            }
            arg.range = rangeFrom(start);
            typeArgs.push_back(smove(arg));
        } while (matchSymbol(SymbolType::Comma));
        return typeArgs;
    }

    std::vector<ModifierFlag> Parser::parseModifierFlags()
    {
        std::vector<ModifierFlag> modifiers;
        for (;;)
        {
            const auto start = tokenPointer;
            ModifierFlag modifier;
            if (canBeAnnotation())
            {
                modifier.annotation = parseAnnotation();
            }
            else if (langLevelMeet(LangLevel::Seventeen) && peek().content == u"non"
                && peek(1).symbol == SymbolType::Minus && peek(2).keyword == SEALED
                && peek().range.end.offsetInFile == peek(1).range.begin.offsetInFile
                && peek(1).range.end.offsetInFile == peek(2).range.begin.offsetInFile)
            {
                // The lexer supplies the three adjacent tokens of 'non-sealed'.
                modifier.flagType = FlagType::NonSealed;
                advance();
                advance();
                advance();
            }
            else if (checkKeyword() && (modifier.flagType = flagTypeFromKeyword(*peek().keyword)))
            {
                advance();
            }
            else
            {
                return modifiers;
            }
            modifier.range = rangeFrom(start);
            modifiers.push_back(smove(modifier));
        }
    }

    SwitchLabel Parser::parseSwitchLabel()
    {
        const auto start = tokenPointer;
        SwitchLabel label;
        if (checkKeyword(DEFAULT))
        {
            label.range = advance().range;
            label.hasDefault = true;
            return label;
        }

        expectKeyword(CASE);
        if (peek().tokenType == TokenType::NullLiteral)
        {
            if (!langLevelMeet(LangLevel::TwentyOne))
            {
                throw ParsingError(ParserExceptionType::InvalidSwitchLabel,
                    ParserErrorFormat::InvalidSwitchLabel, peek());
            }
            label.caseExprs.push_back(parseBasicLiteral());
            if (matchSymbol(SymbolType::Comma))
            {
                expectKeyword(DEFAULT);
                label.hasDefault = true;
            }
        }
        else if (langLevelMeet(LangLevel::TwentyOne) && lookAhead([this]
        {
            parseInstanceOfPattern(nullptr, false);
            return checkSymbol(SymbolType::Comma) || checkSymbol(SymbolType::Colon)
                || checkSymbol(SymbolType::Arrow) || checkKeyword(WHEN);
        }))
        {
            do
            {
                label.patterns.push_back(parseInstanceOfPattern(nullptr, false));
            } while (matchSymbol(SymbolType::Comma));
            if (matchKeyword(WHEN))
            {
                label.guardExpr = parseAssignExpr(false);
            }
        }
        else
        {
            do
            {
                label.caseExprs.push_back(parseConstantValue());
            } while (langLevelMeet(LangLevel::Fourteen) && matchSymbol(SymbolType::Comma));
        }
        label.range = rangeFrom(start);
        return label;
    }

    AnnotationArg Parser::parseAnnotationArg()
    {
        const auto start = tokenPointer;
        AnnotationArg arg;
        arg.name = expectIdentifier().content;
        expectSymbol(SymbolType::Assign);
        arg.value = parseElementValue();
        arg.range = rangeFrom(start);
        return arg;
    }

    std::vector<GenericParameter> Parser::parseGenericParameters()
    {
        expectSymbol(SymbolType::LAngleBracket);

        std::vector<GenericParameter> parameters;

        do
        {
            const auto start = tokenPointer;
            GenericParameter parameter;
            parameter.annotations = parseAnnotations();
            parameter.name = expectIdentifier().content;

            if (matchKeyword(EXTENDS))
            {
                do
                {
                    TypeNode type = parseTypeNode();
                    if (!jcutils::canExtImplTo(type))
                    {
                        throw ParsingError(ParserExceptionType::CannotExtendsTo,
                            ParserErrorFormat::CannotExtendsTo, type.range);
                    }
                    parameter.bounds.push_back(smove(type));
                }
                while (matchSymbol(SymbolType::Ampersand));
            }

            parameter.range = rangeFrom(start);
            parameters.push_back(smove(parameter));
        }
        while (matchSymbol(SymbolType::Comma));

        expectTypeClose();
        return parameters;
    }

    CatchClause Parser::parseCatchClause()
    {
        CatchClause catchClause;

        catchClause.range = expectKeyword(CATCH).range;
        expectSymbol(SymbolType::LParen);

        catchClause.modifiers = parseModifierFlags();
        bool seenFinal = false;
        for (const auto& modifier : catchClause.modifiers)
        {
            if (!modifier.flagType)
            {
                continue;
            }
            if (modifier.flagType != FlagType::Final)
            {
                throw ParsingError(ParserExceptionType::ModifierNotAllowedForCatchParameter,
                    ParserErrorFormat::ModifierNotAllowedForCatchParameter, modifier.range);
            }
            if (seenFinal)
            {
                throw ParsingError(ParserExceptionType::DuplicateModifier,
                    ParserErrorFormat::DuplicateModifier, modifier.range);
            }
            seenFinal = true;
        }

        do
        {
            TypeNode type = parseTypeNode();
            if (type.objectType != ObjectType::Class)
            {
                throw ParsingError(ParserExceptionType::ExpectThrowableType,
                    ParserErrorFormat::ExpectThrowableType, type.range);
            }
            catchClause.exceptionTypes.push_back(smove(type));
        } while (matchSymbol(SymbolType::Pipe));

        catchClause.name = expectIdentifier().content;

        expectSymbol(SymbolType::RParen);

        catchClause.body = parseBlock();
        catchClause.range->end = catchClause.body->range->end;

        return catchClause;
    }
} // javac::ast
