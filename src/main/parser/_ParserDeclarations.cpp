#include "Parser.h"

#include <algorithm>
#include <utility>

#include "ParserException.h"
#include "ParserUtil.h"

namespace javac
{
    PackageDecl Parser::parsePackageDecl(std::vector<Annotation> annotations)
    {
        PackageDecl decl;
        decl.range = expectKeyword(PACKAGE).range;
        decl.annotations = std::move(annotations);
        if (!decl.annotations.empty())
        {
            decl.range->begin = decl.annotations.front().range->begin;
        }
        decl.name = parseQualifiedName();
        decl.range->end = expectSymbol(SymbolType::Semicolon).range.end;
        return decl;
    }

    ImportDecl Parser::parseImportDecl()
    {
        ImportDecl decl;
        decl.range = expectKeyword(IMPORT).range;

        const bool isStatic = matchKeyword(STATIC);
        if (isStatic)
        {
            decl.importType = ImportType::Static;
        }
        else if (langLevelMeet(LangLevel::TwentyFive) && checkKeyword(MODULE) && peek(1).canBeIdentifier)
        {
            advance();
            decl.importType = ImportType::Module;
            decl.name = parseQualifiedName();
            decl.range->end = expectSymbol(SymbolType::Semicolon).range.end;
            return decl;
        }

        decl.name = expectIdentifier().content;
        while (matchSymbol(SymbolType::Dot))
        {
            if (matchSymbol(SymbolType::Star))
            {
                decl.importType = isStatic ? ImportType::StaticOnDemand : ImportType::TypeOnDemand;
                break;
            }
            decl.name += u'.';
            decl.name += expectIdentifier().content;
        }
        decl.range->end = expectSymbol(SymbolType::Semicolon).range.end;
        return decl;
    }

    bool Parser::checkTypeDecl() const
    {
        return checkKeyword(CLASS) || checkKeyword(INTERFACE) || checkKeyword(ENUM)
            || (checkSymbol(SymbolType::AtSign) && peek(1).keyword == INTERFACE)
            || (langLevelMeet(LangLevel::Sixteen) && checkKeyword(RECORD) && peek(1).canBeIdentifier
                && (peek(2).symbol == SymbolType::LParen || peek(2).symbol == SymbolType::LAngleBracket));
    }

    Uptr<TypeDecl> Parser::parseTypeDecl(std::vector<ModifierFlag> modifiers, jcutils::ClassDeclContext context)
    {
        if (!checkTypeDecl())
        {
            throw parser_exception(ParserExceptionType::InvalidTypeDeclaration, peek(), "Expected a type declaration");
        }

        if (const auto* invalid = jcutils::findInvalidClassModifier(modifiers, sourceLangLevel, context))
        {
            throw parser_exception(ParserExceptionType::ModifierNotAllowedForClass, invalid->range);
        }
        if (const auto conflict = jcutils::findModifierConflict(modifiers, jcutils::ModifierDeclaration::Class))
        {
            throw parser_exception(conflict->exception, conflict->range);
        }

        const bool normalClass = checkKeyword(CLASS);
        const bool normalInterface = checkKeyword(INTERFACE);
        const bool annotation = checkSymbol(SymbolType::AtSign);
        const bool record = checkKeyword(RECORD);
        for (const auto& modifier : modifiers)
        {
            if ((!normalClass && !record && modifier.flagType == FlagType::Final)
                || (!(normalClass || normalInterface || annotation) && modifier.flagType == FlagType::Abstract)
                || (!(normalClass || normalInterface)
                    && (modifier.flagType == FlagType::Sealed || modifier.flagType == FlagType::NonSealed)))
            {
                throw parser_exception(ParserExceptionType::ModifierNotAllowedForClass, modifier.range);
            }
        }

        const auto start = tokenPointer;
        Uptr<TypeDecl> decl;
        if (normalClass)
        {
            decl = makeUniq<ClassDecl>(parseClassDecl(std::move(modifiers), context));
        }
        else if (normalInterface)
        {
            decl = makeUniq<InterfaceDecl>(parseInterfaceDecl(std::move(modifiers), context));
        }
        else if (annotation)
        {
            decl = makeUniq<AnnotationDecl>(parseAnnotationDecl(std::move(modifiers), context));
        }
        else if (checkKeyword(ENUM))
        {
            decl = makeUniq<EnumDecl>(parseEnumDecl(std::move(modifiers), context));
        }
        else
        {
            decl = makeUniq<RecordDecl>(parseRecordDecl(std::move(modifiers)));
        }
        decl->range = rangeFrom(start);
        if (!decl->modifiers.empty())
        {
            decl->range->begin = decl->modifiers.front().range->begin;
        }
        return decl;
    }

    std::vector<TypeNode> Parser::parseTypeList(ParserExceptionType invalidType, SymbolType separator)
    {
        std::vector<TypeNode> types;
        do
        {
            const Token start = peek();
            auto type = parseTypeNode();
            if (!(invalidType == ParserExceptionType::CannotPermitsTo
                ? jcutils::canPermit(type) : jcutils::canExtImplTo(type)))
            {
                throw parser_exception(invalidType, start);
            }
            types.push_back(std::move(type));
        } while (matchSymbol(separator));
        return types;
    }

    void Parser::parseTypeBody(std::vector<Uptr<Decl>>& members, std::u16string_view className,
        jcutils::ClassDeclContext classContext, jcutils::MethodDeclContext methodContext)
    {
        expectSymbol(SymbolType::LBrace);
        parseTypeMembers(members, className, classContext, methodContext);
        expectSymbol(SymbolType::RBrace);
    }

    void Parser::parseTypeMembers(std::vector<Uptr<Decl>>& members, std::u16string_view className,
        jcutils::ClassDeclContext classContext, jcutils::MethodDeclContext methodContext)
    {
        while (!isAtEnd() && !checkSymbol(SymbolType::RBrace))
        {
            const auto start = tokenPointer;
            if (matchSymbol(SymbolType::Semicolon))
            {
                continue;
            }
            try
            {
                auto member = parseNormalClassMember(className, classContext, methodContext);
                member->range = rangeFrom(start);
                members.push_back(std::move(member));
            }
            catch (const parser_exception& error)
            {
                exceptions.push_back(error);
                recover(start, true);
            }
        }
    }

    ClassDecl Parser::parseClassDecl(std::vector<ModifierFlag> modifiers, jcutils::ClassDeclContext context)
    {
        expectKeyword(CLASS);

        ClassDecl decl;
        decl.modifiers = std::move(modifiers);
        decl.name = expectIdentifier().content;
        if (checkSymbol(SymbolType::LAngleBracket))
        {
            decl.typeParameters = parseGenericParameters();
        }

        if (matchKeyword(EXTENDS))
        {
            const Token start = peek();
            decl.superClass = parseTypeNode();
            if (!jcutils::canExtImplTo(*decl.superClass))
            {
                throw parser_exception(ParserExceptionType::CannotExtendsTo, start);
            }
        }
        if (matchKeyword(IMPLEMENTS))
        {
            decl.interfaces = parseTypeList(ParserExceptionType::CannotImplementsTo);
        }
        if (langLevelMeet(LangLevel::Seventeen) && matchKeyword(PERMITS))
        {
            decl.permittedTypes = parseTypeList(ParserExceptionType::CannotPermitsTo);
        }

        const auto bodyContext = jcutils::isInterfaceBody(context) || jcutils::haveModifier(decl.modifiers, FlagType::Static)
            ? jcutils::ClassDeclContext::StaticMember : context;
        const auto methodContext = jcutils::haveModifier(decl.modifiers, FlagType::Abstract)
            ? jcutils::MethodDeclContext::WithinAbstractClass : jcutils::MethodDeclContext::Normal;
        parseTypeBody(decl.members, decl.name, bodyContext, methodContext);
        return decl;
    }

    InterfaceDecl Parser::parseInterfaceDecl(std::vector<ModifierFlag> modifiers, jcutils::ClassDeclContext context)
    {
        const auto& start = expectKeyword(INTERFACE);
        if (context == jcutils::ClassDeclContext::Local && !langLevelMeet(LangLevel::Sixteen))
        {
            throw parser_exception(ParserExceptionType::InvalidTypeDeclaration, start);
        }
        InterfaceDecl decl;
        decl.modifiers = std::move(modifiers);
        decl.name = expectIdentifier().content;
        if (checkSymbol(SymbolType::LAngleBracket))
        {
            decl.typeParameters = parseGenericParameters();
        }
        if (matchKeyword(EXTENDS))
        {
            decl.superInterfaces = parseTypeList(ParserExceptionType::CannotExtendsTo);
        }
        if (langLevelMeet(LangLevel::Seventeen) && matchKeyword(PERMITS))
        {
            decl.permittedTypes = parseTypeList(ParserExceptionType::CannotPermitsTo);
        }
        parseTypeBody(decl.members, decl.name,
            jcutils::ClassDeclContext::WithinInterface, jcutils::MethodDeclContext::WithinInterface);
        return decl;
    }

    AnnotationDecl Parser::parseAnnotationDecl(std::vector<ModifierFlag> modifiers, jcutils::ClassDeclContext context)
    {
        const auto& start = expectSymbol(SymbolType::AtSign);
        expectKeyword(INTERFACE);
        if (context == jcutils::ClassDeclContext::Local)
        {
            throw parser_exception(ParserExceptionType::InvalidTypeDeclaration, start);
        }
        AnnotationDecl decl;
        decl.modifiers = std::move(modifiers);
        decl.name = expectIdentifier().content;
        parseTypeBody(decl.members, decl.name,
            jcutils::ClassDeclContext::WithinAnnotation, jcutils::MethodDeclContext::WithinAnnotation);
        return decl;
    }

    EnumDecl Parser::parseEnumDecl(std::vector<ModifierFlag> modifiers, jcutils::ClassDeclContext context)
    {
        const auto& start = expectKeyword(ENUM);
        if (context == jcutils::ClassDeclContext::Local && !langLevelMeet(LangLevel::Sixteen))
        {
            throw parser_exception(ParserExceptionType::InvalidTypeDeclaration, start);
        }
        EnumDecl decl;
        decl.modifiers = std::move(modifiers);
        decl.name = expectIdentifier().content;
        if (matchKeyword(IMPLEMENTS))
        {
            decl.interfaces = parseTypeList(ParserExceptionType::CannotImplementsTo);
        }

        expectSymbol(SymbolType::LBrace);
        if (!checkSymbol(SymbolType::Semicolon) && !checkSymbol(SymbolType::RBrace) && !matchSymbol(SymbolType::Comma))
        {
            do
            {
                const auto constantStart = tokenPointer;
                EnumConstantDecl constant;
                constant.annotations = parseAnnotations();
                constant.name = expectIdentifier().content;
                if (checkSymbol(SymbolType::LParen))
                {
                    constant.constructorArgs = parseArguments();
                }
                if (checkSymbol(SymbolType::LBrace))
                {
                    parseTypeBody(constant.members.emplace(), {},
                        jcutils::ClassDeclContext::Anonymous, jcutils::MethodDeclContext::Normal);
                }
                constant.range = rangeFrom(constantStart);
                decl.constants.push_back(std::move(constant));
            } while (matchSymbol(SymbolType::Comma)
                && !checkSymbol(SymbolType::Semicolon) && !checkSymbol(SymbolType::RBrace));
        }

        if (matchSymbol(SymbolType::Semicolon))
        {
            parseTypeMembers(decl.members, decl.name,
                jcutils::ClassDeclContext::WithinEnum, jcutils::MethodDeclContext::WithinAbstractClass);
        }
        expectSymbol(SymbolType::RBrace);
        return decl;
    }

    RecordDecl Parser::parseRecordDecl(std::vector<ModifierFlag> modifiers)
    {
        expectKeyword(RECORD);

        RecordDecl decl;
        decl.modifiers = std::move(modifiers);
        decl.name = expectIdentifier().content;
        if (checkSymbol(SymbolType::LAngleBracket))
        {
            decl.typeParameters = parseGenericParameters();
        }

        expectSymbol(SymbolType::LParen);
        if (!checkSymbol(SymbolType::RParen))
        {
            do
            {
                const auto start = tokenPointer;
                RecordComponent component;
                component.annotations = parseAnnotations();
                const Token typeStart = peek();
                component.type = parseTypeNode({}, &component.varargs);
                if (component.type.objectType == ObjectType::Void)
                {
                    throw parser_exception(ParserExceptionType::VoidAsTypeSpecification, typeStart);
                }
                component.name = expectIdentifier().content;
                component.range = rangeFrom(start);
                const bool varargs = component.varargs.has_value();
                decl.components.push_back(std::move(component));
                if (varargs)
                {
                    break;
                }
            } while (matchSymbol(SymbolType::Comma));
        }
        expectSymbol(SymbolType::RParen);
        if (matchKeyword(IMPLEMENTS))
        {
            decl.interfaces = parseTypeList(ParserExceptionType::CannotImplementsTo);
        }
        parseTypeBody(decl.members, decl.name,
            jcutils::ClassDeclContext::WithinRecord, jcutils::MethodDeclContext::Normal);
        return decl;
    }

    Uptr<Decl> Parser::parseNormalClassMember(std::u16string_view className,
        jcutils::ClassDeclContext classContext, jcutils::MethodDeclContext methodContext,
        std::vector<ModifierFlag> modifiers)
    {
        const bool isAnonymous = classContext == jcutils::ClassDeclContext::Anonymous;
        const bool restrictAnonymousStatics = isAnonymous && !langLevelMeet(LangLevel::Sixteen);
        const bool compactUnit = classContext == jcutils::ClassDeclContext::Compact;
        const bool record = classContext == jcutils::ClassDeclContext::WithinRecord;

        // Try parse an initializer such as a static block.
        const bool isStatic = modifiers.empty() && checkKeyword(STATIC) && peek(1).symbol == SymbolType::LBrace;
        if (isStatic || checkSymbol(SymbolType::LBrace))
        {
            if (!modifiers.empty() || jcutils::isInterfaceBody(classContext) || compactUnit)
            {
                throw parser_exception(ParserExceptionType::InvalidClassMember, peek());
            }
            if (isStatic && restrictAnonymousStatics)
            {
                throw parser_exception(ParserExceptionType::StaticMemberInAnonymousClassBeforeJava16, peek());
            }
            if (isStatic && !langLevelMeet(LangLevel::Sixteen)
                && (classContext == jcutils::ClassDeclContext::Member || classContext == jcutils::ClassDeclContext::Local))
            {
                throw parser_exception(ParserExceptionType::StaticInitializerInMemberClass, peek());
            }
            if (!isStatic && record)
            {
                throw parser_exception(ParserExceptionType::InstanceMemberNotAllowedInRecord, peek());
            }
            return parseInitializerDecl();
        }

        if (modifiers.empty())
        {
            modifiers = parseModifierFlags();
        }
        const bool restrictedStatic = restrictAnonymousStatics && jcutils::haveModifier(modifiers, FlagType::Static);

        if (checkTypeDecl())
        {
            if (restrictedStatic || (restrictAnonymousStatics && !checkKeyword(CLASS)))
            {
                throw parser_exception(ParserExceptionType::StaticMemberInAnonymousClassBeforeJava16, peek());
            }
            const auto context = jcutils::isInterfaceBody(classContext)
                ? classContext : jcutils::ClassDeclContext::Member;
            return parseTypeDecl(std::move(modifiers), context);
        }

        std::vector<GenericParameter> typeParameters;
        const Token& prefixStart = peek();
        if (checkSymbol(SymbolType::LAngleBracket))
        {
            typeParameters = parseGenericParameters();
        }
        // Check for constructor
        const bool compactConstructor = record && checkIdentifier() && peek(1).symbol == SymbolType::LBrace;
        if (checkIdentifier() && (peek(1).symbol == SymbolType::LParen || compactConstructor))
        {
            const Token& name = expectIdentifier();
            if (isAnonymous)
            {
                throw parser_exception(ParserExceptionType::ConstructorInAnonymousClass, name);
            }
            if (compactUnit)
            {
                throw parser_exception(ParserExceptionType::ConstructorNotAllowedInContext, name);
            }
            if (name.content != className)
            {
                throw parser_exception(ParserExceptionType::ConstructorNameMismatch, name);
            }
            return makeUniq<ConstructorDecl>(parseConstructorDecl(std::move(modifiers), classContext,
                std::move(typeParameters), name, compactConstructor));
        }

        // Check for field and method
        // parseTypeNode() handles primitive and reference types.
        const Token& typeStart = peek();
        TypeNode type = parseTypeNode();
        const Token& name = expectIdentifier();

        // '(' means is a method
        if (checkSymbol(SymbolType::LParen))
        {
            if (restrictedStatic)
            {
                throw parser_exception(ParserExceptionType::StaticMemberInAnonymousClassBeforeJava16, name);
            }
            return makeUniq<MethodDecl>(
                parseMethodDecl(std::move(modifiers),
                    methodContext,
                    std::move(typeParameters),
                    std::move(type),
                    typeStart,
                    name));
        }

        if (!checkSymbol(SymbolType::LBracket)
            && !canBeAnnotation()
            && !checkSymbol(SymbolType::Assign)
            && !checkSymbol(SymbolType::Comma)
            && !checkSymbol(SymbolType::Semicolon))
        {
            throw parser_exception(ParserExceptionType::InvalidClassMember, peek());
        }

        // <T> void method(), field declaration cannot start with <
        if (!typeParameters.empty())
        {
            throw parser_exception(ParserExceptionType::TypeParametersNotAllowedForField, prefixStart);
        }
        // void method(), field declaration cannot have type void
        if (type.objectType == ObjectType::Void)
        {
            throw parser_exception(ParserExceptionType::VoidAsTypeSpecification, typeStart);
        }
        if (record && !jcutils::haveModifier(modifiers, FlagType::Static))
        {
            throw parser_exception(ParserExceptionType::InstanceMemberNotAllowedInRecord, name);
        }
        return makeUniq<FieldDecl>(parseFieldDecl(std::move(modifiers), classContext, std::move(type), name));
    }

    FieldDecl Parser::parseFieldDecl(std::vector<ModifierFlag> modifiers, jcutils::ClassDeclContext context,
        TypeNode type, const Token& firstName)
    {
        FieldDecl fieldDecl;
        if (const auto* invalid = jcutils::findInvalidFieldModifier(modifiers, context))
        {
            throw parser_exception(ParserExceptionType::ModifierNotAllowedForField, invalid->range);
        }
        if (const auto conflict = jcutils::findModifierConflict(modifiers, jcutils::ModifierDeclaration::Field))
        {
            throw parser_exception(conflict->exception, conflict->range);
        }
        fieldDecl.modifiers = std::move(modifiers);

        fieldDecl.type = std::move(type);

        const bool requiresConstantInitializer = context == jcutils::ClassDeclContext::Anonymous
            && !langLevelMeet(LangLevel::Sixteen) && jcutils::haveModifier(fieldDecl.modifiers, FlagType::Static);
        if (requiresConstantInitializer && !jcutils::haveModifier(fieldDecl.modifiers, FlagType::Final))
        {
            throw parser_exception(ParserExceptionType::StaticMemberInAnonymousClassBeforeJava16, firstName);
        }

        const Token* name = &firstName;
        while (true)
        {
            VariableDeclarator variableDeclarator;
            const auto start = tokenPointer - 1;
            variableDeclarator.name = name->content;
            variableDeclarator.dimensions = parseArrayDimension();
            if (requiresConstantInitializer && (fieldDecl.type.objectType == ObjectType::Array
                || !variableDeclarator.dimensions.empty() || !checkSymbol(SymbolType::Assign)))
            {
                throw parser_exception(ParserExceptionType::StaticMemberInAnonymousClassBeforeJava16, *name);
            }
            if (matchSymbol(SymbolType::Assign))
            {
                variableDeclarator.initializer = parseVariableInitializer();
            }
            else if (jcutils::isInterfaceBody(context))
            {
                throw parser_exception(ParserExceptionType::InterfaceFieldRequiresInitializer, peek());
            }
            variableDeclarator.range = rangeFrom(start);
            fieldDecl.declarators.push_back(std::move(variableDeclarator));
            if (!matchSymbol(SymbolType::Comma))
            {
                break;
            }
            name = &expectIdentifier();
        }

        expectSymbol(SymbolType::Semicolon);

        return fieldDecl;
    }

    VariableDecl Parser::parseVariableDecl(std::vector<ModifierFlag> modifiers, bool consumeSemiColon,
        jcutils::VariableDeclContext context)
    {
        VariableDecl declaration;
        declaration.range = peek().range;
        if (modifiers.empty())
        {
            modifiers = parseModifierFlags();
        }
        if (!modifiers.empty() && modifiers.front().range)
        {
            declaration.range->begin = modifiers.front().range->begin;
        }

        bool seenFinal = false;
        for (const auto& modifier : modifiers)
        {
            if (!modifier.flagType)
            {
                continue;
            }
            if (modifier.flagType != FlagType::Final)
            {
                throw parser_exception(ParserExceptionType::ModifierNotAllowedForLocalVariable, modifier.range);
            }
            if (seenFinal)
            {
                throw parser_exception(ParserExceptionType::DuplicateModifier, modifier.range);
            }
            seenFinal = true;
        }
        declaration.modifiers = std::move(modifiers);

        const Token typeStart = peek();
        const bool inferred = langLevelMeet(LangLevel::Ten) && checkKeyword(VAR) && peek(1).symbol != SymbolType::Dot;
        const bool enhancedFor = context == jcutils::VariableDeclContext::EnhancedFor;
        const bool tryResource = context == jcutils::VariableDeclContext::TryResource;
        if (inferred)
        {
            declaration.type.objectType = ObjectType::Inferred;
            declaration.type.range = advance().range;
            if (checkSymbol(SymbolType::LBracket) || canBeAnnotation())
            {
                throw parser_exception(ParserExceptionType::ArrayDimensionInInferredVar, peek());
            }
        }
        else
        {
            declaration.type = parseTypeNode();
            if (declaration.type.objectType == ObjectType::Void)
            {
                throw parser_exception(ParserExceptionType::VoidAsTypeSpecification, typeStart);
            }
        }

        do
        {
            VariableDeclarator declarator;
            const Token& name = allowUnnamedVariables() && checkKeyword(UNDERSCORE)
                ? advance() : expectIdentifier();
            declarator.range = name.range;
            declarator.name = name.content;
            const Token dimensionsStart = peek();
            declarator.dimensions = parseArrayDimension();
            if (inferred && !declarator.dimensions.empty())
            {
                throw parser_exception(ParserExceptionType::ArrayDimensionInInferredVar,dimensionsStart);
            }

            if (tryResource && !declarator.dimensions.empty())
            {
                throw parser_exception(ParserExceptionType::ArrayDimensionInTryResource,dimensionsStart);
            }

            if (checkSymbol(SymbolType::Assign))
            {
                if (enhancedFor)
                {
                    throw parser_exception(ParserExceptionType::InitializerNotAllowedForEnhancedFor, peek());
                }
                advance();
                if (inferred && checkSymbol(SymbolType::LBrace))
                {
                    throw parser_exception(ParserExceptionType::ArrayInitializerInInferredVar,peek());
                }
                declarator.initializer = parseVariableInitializer();
            }
            else if (tryResource)
            {
                throw parser_exception(ParserExceptionType::ExpectAssign, peek());
            }
            else if (inferred && !enhancedFor)
            {
                throw parser_exception(ParserExceptionType::ExpectInitializerForInferredVar,name);
            }

            declarator.range->end = tokens().at(tokenPointer - 1).range.end;
            declaration.declarators.push_back(std::move(declarator));
            if ((inferred || enhancedFor || tryResource) && checkSymbol(SymbolType::Comma))
            {
                throw parser_exception(ParserExceptionType::MultipleVarDeclarations, peek());
            }
        } while (matchSymbol(SymbolType::Comma));

        declaration.range->end = declaration.declarators.back().range->end;
        if (consumeSemiColon)
        {
            declaration.range->end = expectSymbol(SymbolType::Semicolon).range.end;
        }
        return declaration;
    }

    Uptr<InitializerDecl> Parser::parseInitializerDecl()
    {
        const auto start = tokenPointer;
        InitializerDecl decl;
        decl.isStatic = matchKeyword(STATIC);
        decl.body = parseBlock();
        decl.range = rangeFrom(start);
        return makeUniq<InitializerDecl>(std::move(decl));
    }

    MethodDecl Parser::parseMethodDecl(std::vector<ModifierFlag> modifiers,
        jcutils::MethodDeclContext context, std::vector<GenericParameter> typeParameters,
        TypeNode returnType, const Token& returnTypeStart, const Token& name)
    {
        MethodDecl methodDecl;
        if (const auto* invalid = jcutils::findInvalidMethodModifier(modifiers, context, sourceLangLevel))
        {
            throw parser_exception(ParserExceptionType::ModifierNotAllowedForMethod, invalid->range);
        }
        if (const auto conflict = jcutils::findModifierConflict(modifiers, jcutils::ModifierDeclaration::Method))
        {
            throw parser_exception(conflict->exception, conflict->range);
        }
        const auto abstractModifier = std::ranges::find(modifiers, FlagType::Abstract, &ModifierFlag::flagType);
        const bool isAbstract = abstractModifier != modifiers.end();
        if (isAbstract && context == jcutils::MethodDeclContext::Normal)
        {
            throw parser_exception(ParserExceptionType::AbstractMethodInNonAbstractClass, abstractModifier->range);
        }

        const bool annotationElement = context == jcutils::MethodDeclContext::WithinAnnotation;
        const bool isStatic = jcutils::haveModifier(modifiers, FlagType::Static);


        const bool classMethod = context == jcutils::MethodDeclContext::Normal
            || context == jcutils::MethodDeclContext::WithinAbstractClass;
        const bool needsBody = classMethod
            ? !isAbstract && !jcutils::haveModifier(modifiers, FlagType::Native)
            : context == jcutils::MethodDeclContext::WithinInterface
                && (isStatic || jcutils::haveModifier(modifiers, FlagType::Default)
                    || jcutils::haveModifier(modifiers, FlagType::Private));
        methodDecl.modifiers = std::move(modifiers);
        if (annotationElement && !typeParameters.empty())
        {
            throw parser_exception(ParserExceptionType::TypeParametersNotAllowedForAnnotationElement, returnTypeStart);
        }
        methodDecl.typeParameters = std::move(typeParameters);
        methodDecl.returnType = std::move(returnType);
        methodDecl.name = name.content;

        expectSymbol(SymbolType::LParen);
        const Token firstParameter = peek();
        methodDecl.parameters = parseMethodParameters(&methodDecl.receiverParam);
        if (methodDecl.receiverParam && (annotationElement || isStatic || methodDecl.receiverParam->qualifier))
        {
            throw parser_exception(ParserExceptionType::ReceiverParameterNotAllowed, methodDecl.receiverParam->range);
        }
        if (annotationElement && !methodDecl.parameters.empty())
        {
            throw parser_exception(ParserExceptionType::ExpectSymbol, firstParameter,
                "Annotation elements cannot declare parameters");
        }

        if (methodDecl.returnType.objectType != ObjectType::Void)
        {
            methodDecl.returnDimensions = parseArrayDimension();
        }

        if (annotationElement)
        {
            const auto& returnType = methodDecl.returnType;
            const auto& elementType = returnType.elementType ? *returnType.elementType : returnType;
            // Resolve named enum and annotation types during type checking.
            const bool classLiteralType = elementType.nameParts.size() == 1
                ? elementType.nameParts.front().name == u"Class"
                : elementType.nameParts.size() == 3 && elementType.nameParts[0].name == u"java"
                    && elementType.nameParts[1].name == u"lang" && elementType.nameParts[2].name == u"Class"
                    && elementType.nameParts[0].typeArguments.empty() && elementType.nameParts[1].typeArguments.empty();
            if (elementType.objectType == ObjectType::Void
                || (elementType.objectType == ObjectType::GenericClass
                    && (!classLiteralType || elementType.nameParts.back().typeArguments.size() != 1))
                || returnType.dimensions.size() + methodDecl.returnDimensions.size() > 1)
            {
                throw parser_exception(ParserExceptionType::InvalidAnnotationElementType, returnTypeStart);
            }
            if (matchKeyword(DEFAULT))
            {
                methodDecl.defaultValue = parseElementValue();
            }
            expectSymbol(SymbolType::Semicolon);
            return methodDecl;
        }

        if (matchKeyword(THROWS))
        {
            methodDecl.thrownTypes = parseTypeList(ParserExceptionType::InvalidThrowsType);
        }

        if (needsBody)
        {
            methodDecl.body = parseBlock();
        }
        else
        {
            expectSymbol(SymbolType::Semicolon);
        }

        return methodDecl;
    }

    ConstructorDecl Parser::parseConstructorDecl(std::vector<ModifierFlag> modifiers,
        jcutils::ClassDeclContext context, std::vector<GenericParameter> typeParameters, const Token& name, bool compact)
    {
        if (jcutils::isInterfaceBody(context))
        {
            throw parser_exception(ParserExceptionType::ConstructorNotAllowedInContext, name);
        }

        ConstructorDecl methodDecl;
        if (const auto* invalid = jcutils::findInvalidConstructorModifier(modifiers))
        {
            throw parser_exception(ParserExceptionType::ModifierNotAllowedForConstructor, invalid->range);
        }
        if (const auto conflict = jcutils::findModifierConflict(modifiers, jcutils::ModifierDeclaration::Constructor))
        {
            throw parser_exception(conflict->exception, conflict->range);
        }
        methodDecl.modifiers = std::move(modifiers);

        methodDecl.typeParameters = std::move(typeParameters);
        methodDecl.name = name.content;
        methodDecl.isCompact = compact;

        if (context == jcutils::ClassDeclContext::WithinEnum
            && (jcutils::haveModifier(methodDecl.modifiers, FlagType::Public)
                || jcutils::haveModifier(methodDecl.modifiers, FlagType::Protected)))
        {
            throw parser_exception(ParserExceptionType::ModifierNotAllowedForConstructor, name);
        }
        if (compact)
        {
            if (!methodDecl.typeParameters.empty())
            {
                throw parser_exception(ParserExceptionType::InvalidClassMember, name);
            }
            methodDecl.body = parseBlock();
            return methodDecl;
        }

        expectSymbol(SymbolType::LParen);
        methodDecl.parameters = parseMethodParameters(&methodDecl.receiverParam);
        if (const auto& receiver = methodDecl.receiverParam)
        {
            if (context != jcutils::ClassDeclContext::Member || !receiver->qualifier)
            {
                throw parser_exception(ParserExceptionType::ReceiverParameterNotAllowed, receiver->range);
            }
        }

        if (matchKeyword(THROWS))
        {
            methodDecl.thrownTypes = parseTypeList(ParserExceptionType::InvalidThrowsType);
        }

        methodDecl.body = parseBlock(true);

        return methodDecl;
    }

    std::vector<Uptr<ParameterDecl>> Parser::parseMethodParameters(
        std::optional<ReceiverParameter>* receiver, bool lambda)
    {
        std::vector<Uptr<ParameterDecl>> decls;
        std::optional<bool> inferredLambda;
        if (matchSymbol(SymbolType::RParen))
        {
            return decls;
        }

        do
        {
            const auto start = tokenPointer;
            auto parameter = makeUniq<ParameterDecl>();
            bool seenFinal = false;
            while (checkKeyword(FINAL) || canBeAnnotation())
            {
                for (auto& annotation : parseAnnotations())
                {
                    ModifierFlag modifier;
                    modifier.range = annotation.range;
                    modifier.annotation = std::move(annotation);
                    parameter->modifiers.push_back(std::move(modifier));
                }

                if (checkKeyword(FINAL))
                {
                    if (seenFinal)
                    {
                        throw parser_exception(ParserExceptionType::DuplicateFinalInParameterTypeSpecification,peek());
                    }
                    seenFinal = true;
                    ModifierFlag modifier;
                    modifier.range = advance().range;
                    modifier.flagType = FlagType::Final;
                    parameter->modifiers.push_back(std::move(modifier));
                }
            }

            const Token typeStart = peek();
            const bool inferred = lambda && langLevelMeet(LangLevel::Eleven) && checkKeyword(VAR);
            if (inferred)
            {
                auto& type = parameter->type.emplace();
                type.objectType = ObjectType::Inferred;
                type.range = advance().range;
            }
            else
            {
                parameter->type = parseTypeNode({}, &parameter->varargs);
            }
            if (lambda && inferredLambda && *inferredLambda != inferred)
            {
                throw parser_exception(ParserExceptionType::InvalidInferredVariableDeclaration, typeStart);
            }
            inferredLambda = inferred;
            if (parameter->type->objectType == ObjectType::Void)
            {
                throw parser_exception(ParserExceptionType::VoidAsTypeSpecification,typeStart);
            }
            if (checkKeyword(THIS) || (checkIdentifier() && peek(1).symbol == SymbolType::Dot
                && peek(2).keyword == THIS))
            {
                if (!receiver || !decls.empty() || *receiver || seenFinal || parameter->varargs
                    || !jcutils::isActualClass(*parameter->type))
                {
                    throw parser_exception(ParserExceptionType::ReceiverParameterNotAllowed, rangeFrom(start));
                }
                ReceiverParameter parameterDecl;
                parameterDecl.type = std::move(*parameter->type);
                auto& annotations = parameterDecl.type.nameParts.front().annotations;
                for (auto& modifier : parameter->modifiers)
                {
                    annotations.push_back(std::move(*modifier.annotation));
                }
                if (!checkKeyword(THIS))
                {
                    parameterDecl.qualifier = expectIdentifier().content;
                    expectSymbol(SymbolType::Dot);
                }
                expectKeyword(THIS);
                parameterDecl.range = rangeFrom(start);
                receiver->emplace(std::move(parameterDecl));
                continue;
            }

            parameter->name = lambda && allowUnnamedVariables() && checkKeyword(UNDERSCORE)
                ? advance().content : expectIdentifier().content;
            if (!parameter->varargs)
            {
                parameter->dimensions = parseArrayDimension();
            }

            if (inferred && !parameter->dimensions.empty())
            {
                throw parser_exception(ParserExceptionType::ArrayDimensionInInferredVar, rangeFrom(start));
            }
            if (!lambda && extensionEnabled(JavacExtension::AllowDefaultParameters) && matchSymbol(SymbolType::Assign))
            {
                parameter->defaultValue = parseVariableInitializer();
            }

            parameter->range = rangeFrom(start);
            const bool isVarargs = parameter->varargs.has_value();
            decls.push_back(std::move(parameter));
            if (isVarargs)
            {
                break;
            }
        } while (matchSymbol(SymbolType::Comma));

        expectSymbol(SymbolType::RParen);
        return decls;
    }
} // javac
