#include "Parser.h"
#include "main/lexer/Lexer.h"

#include <algorithm>
#include <utility>

#include "ParserException.h"
#include "ParserUtil.h"
#include "main/tool/EncodingTool.h"

namespace javac::ast
{
    bool Parser::checkTypeAlias()
    {
        return extensionEnabled(JavacExtension::AllowTypeAliases) && peek().content == u"using"
            && peek(2).symbol == lex::SymbolType::Assign && lookAhead([this]
            {
                advance();
                return checkIdentifier();
            });
    }

    uptr<TypeAliasDecl> Parser::parseTypeAlias()
    {
        const auto start = tokenPointer;
        advance();
        auto declaration = makeUniq<TypeAliasDecl>();
        declaration->name = expectIdentifier().content;
        expectSymbol(lex::SymbolType::Assign);
        declaration->target = parseTypeNode();
        if (declaration->target.objectType == ObjectType::Void || declaration->target.objectType == ObjectType::Inferred)
        {
            throw ParsingError(ParserExceptionType::InvalidTypeDeclaration,
                "Expected a primitive, reference or array type in a type alias", declaration->target.range);
        }
        expectSymbol(lex::SymbolType::Semicolon);
        declaration->range = rangeFrom(start);
        return declaration;
    }
    using lex::SymbolType;
    using lex::Token;

    PackageDecl Parser::parsePackageDecl(std::vector<Annotation> annotations)
    {
        PackageDecl decl;
        decl.range = expectKeyword(PACKAGE).range;
        decl.annotations = smove(annotations);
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

    uptr<TypeDecl> Parser::parseTypeDecl(std::vector<ModifierFlag> modifiers, jcutils::ClassDeclContext context)
    {
        if (!checkTypeDecl())
        {
            throw ParsingError(ParserExceptionType::InvalidTypeDeclaration,
                ParserErrorFormat::InvalidTypeDeclaration, peek());
        }

        if (const auto* invalid = jcutils::findInvalidClassModifier(modifiers, sourceLangLevel, context))
        {
            throw ParsingError(ParserExceptionType::ModifierNotAllowedForClass,
                ParserErrorFormat::ModifierNotAllowedForClass, invalid->range);
        }
        checkModifierConflicts(modifiers, jcutils::ModifierDeclaration::Class);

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
                throw ParsingError(ParserExceptionType::ModifierNotAllowedForClass,
                    ParserErrorFormat::ModifierNotAllowedForClass, modifier.range);
            }
        }

        const auto start = tokenPointer;
        uptr<TypeDecl> decl;
        if (normalClass)
        {
            decl = makeUniq<ClassDecl>(parseClassDecl(smove(modifiers), context));
        }
        else if (normalInterface)
        {
            decl = makeUniq<InterfaceDecl>(parseInterfaceDecl(smove(modifiers), context));
        }
        else if (annotation)
        {
            decl = makeUniq<AnnotationDecl>(parseAnnotationDecl(smove(modifiers), context));
        }
        else if (checkKeyword(ENUM))
        {
            decl = makeUniq<EnumDecl>(parseEnumDecl(smove(modifiers), context));
        }
        else
        {
            decl = makeUniq<RecordDecl>(parseRecordDecl(smove(modifiers)));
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
            auto type = parseTypeNode();
            if (!(invalidType == ParserExceptionType::CannotPermitsTo
                ? jcutils::canPermit(type) : jcutils::canExtImplTo(type)))
            {
                switch (invalidType)
                {
                    case ParserExceptionType::CannotExtendsTo:
                        throw ParsingError(ParserExceptionType::CannotExtendsTo, ParserErrorFormat::CannotExtendsTo, type.range);
                    case ParserExceptionType::CannotImplementsTo:
                        throw ParsingError(ParserExceptionType::CannotImplementsTo, ParserErrorFormat::CannotImplementsTo, type.range);
                    case ParserExceptionType::CannotPermitsTo:
                        throw ParsingError(ParserExceptionType::CannotPermitsTo, ParserErrorFormat::CannotPermitsTo, type.range);
                    case ParserExceptionType::InvalidThrowsType:
                        throw ParsingError(ParserExceptionType::InvalidThrowsType, ParserErrorFormat::InvalidThrowsType, type.range);
                    default:
                        throw ParsingError(ParserExceptionType::ExpectTypeSpecification,
                            ParserErrorFormat::ExpectTypeSpecification, type.range);
                }
            }
            types.push_back(smove(type));
        } while (matchSymbol(separator));
        return types;
    }

    void Parser::parseTypeBody(std::vector<uptr<Decl>>& members, ustr_view className,
        jcutils::ClassDeclContext classContext, jcutils::MethodDeclContext methodContext)
    {
        expectSymbol(SymbolType::LBrace);
        parseTypeMembers(members, className, classContext, methodContext);
        expectClosingBrace();
    }

    void Parser::parseTypeMembers(std::vector<uptr<Decl>>& members, ustr_view className,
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
                members.push_back(smove(member));
            }
            catch (const ParsingError& error)
            {
                noticeError(error);
                recover(start, RecoveryContext::TypeMember, &error);
            }
        }
    }

    ClassDecl Parser::parseClassDecl(std::vector<ModifierFlag> modifiers, jcutils::ClassDeclContext context)
    {
        expectKeyword(CLASS);

        ClassDecl decl;
        decl.modifiers = smove(modifiers);
        decl.name = expectIdentifier().content;
        if (checkSymbol(SymbolType::LAngleBracket))
        {
            decl.typeParameters = parseGenericParameters();
        }

        if (matchKeyword(EXTENDS))
        {
            decl.superClass = parseTypeNode();
            if (!jcutils::canExtImplTo(*decl.superClass))
            {
                throw ParsingError(ParserExceptionType::CannotExtendsTo,
                    ParserErrorFormat::CannotExtendsTo, decl.superClass->range);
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
            throw ParsingError(ParserExceptionType::InvalidTypeDeclaration,
                ParserErrorFormat::LocalInterfaceRequiresJava16, start);
        }
        InterfaceDecl decl;
        decl.modifiers = smove(modifiers);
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
            throw ParsingError(ParserExceptionType::InvalidTypeDeclaration,
                ParserErrorFormat::LocalAnnotationDeclaration, start);
        }
        AnnotationDecl decl;
        decl.modifiers = smove(modifiers);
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
            throw ParsingError(ParserExceptionType::InvalidTypeDeclaration,
                ParserErrorFormat::LocalEnumRequiresJava16, start);
        }
        EnumDecl decl;
        decl.modifiers = smove(modifiers);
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
                decl.constants.push_back(smove(constant));
            } while (matchSymbol(SymbolType::Comma)
                && !checkSymbol(SymbolType::Semicolon) && !checkSymbol(SymbolType::RBrace));
        }

        if (matchSymbol(SymbolType::Semicolon))
        {
            parseTypeMembers(decl.members, decl.name,
                jcutils::ClassDeclContext::WithinEnum, jcutils::MethodDeclContext::WithinAbstractClass);
        }
        expectClosingBrace();
        return decl;
    }

    // Build members before symbol registration so overload resolution, flow checking and
    // generic signatures use the same declarations as an explicitly written class.
    void Parser::synthesizeRecord(RecordDecl& decl, const std::vector<size_t>& typeStarts)
    {
        ConstructorDecl* compact = nullptr;
        bool canonical = false;
        for (const auto& member : decl.members)
        {
            if (auto* ctor = dynamic_cast<ConstructorDecl*>(member.get()))
            {
                if (ctor->isCompact)
                    compact = ctor;
                else if (ctor->parameters.size() == decl.components.size() && ctor->body)
                {
                    // A secondary constructor must delegate to the canonical one.
                    const auto delegates = std::ranges::any_of(ctor->body->statements, [](const auto& statement)
                    {
                        const auto* call = dynamic_cast<const ConstructorCallStatement*>(statement.get());
                        return call && !call->isSuper;
                    });
                    canonical |= !delegates;
                }
            }
        }
        const auto hasMethod = [&](ustr_view name, size_t arity)
        {
            return std::ranges::any_of(decl.members, [&](const auto& member)
            {
                const auto* method = dynamic_cast<const MethodDecl*>(member.get());
                if (!method || method->name != name || method->parameters.size() != arity)
                    return false;
                if (name != u"equals" || !arity)
                    return true;
                const auto& parameter = *method->parameters.front();
                return parameter.type && !parameter.varargs && parameter.dimensions.empty()
                    && !parameter.type->nameParts.empty() && parameter.type->nameParts.back().name == u"Object";
            });
        };

        // Only the implementation skeleton is synthetic. Reparse each actual type from
        // its tokens, preserving nested generics, array dimensions and annotations.
        ustr body = u"{", parameters, assignments;
        ustr equal = u"true", hash = u"int h=0;", text = u"\"" + decl.name + u"[\"";
        for (const auto& c : decl.components)
        {
            const auto& n = c.name;
            body += u"private final int " + n + u";";
            if (!hasMethod(n, 0))
                body += u"public int " + n + u"(){return this." + n + u";}";
            if (!parameters.empty())
            {
                parameters += u",";
                text += u"+\", \"";
            }
            parameters += u"int " + n;
            assignments += u"this." + n + u"=" + n + u";";
            equal += u" && java.util.Objects.equals(this." + n + u", ((" + decl.name + u")other)." + n + u")";
            hash += u"h=31*h+java.util.Objects.hashCode(this." + n + u");";
            text += u"+\"" + n + u"=\"+this." + n;
        }
        if (!canonical || compact)
        {
            if (jcutils::haveModifier(decl.modifiers, FlagType::Public)) body += u"public ";
            if (jcutils::haveModifier(decl.modifiers, FlagType::Private)) body += u"private ";
            if (jcutils::haveModifier(decl.modifiers, FlagType::Protected)) body += u"protected ";
            body += decl.name + u"(" + parameters + u"){" + assignments + u"}";
        }
        if (!hasMethod(u"equals", 1))
            body += u"public final boolean equals(java.lang.Object other){return other instanceof "
                + decl.name + u" && " + equal + u";}";
        if (!hasMethod(u"hashCode", 0))
            body += u"public final int hashCode(){" + hash + u"return h;}";
        if (!hasMethod(u"toString", 0))
            body += u"public final java.lang.String toString(){return " + text + u"+\"]\";}";
        body += u"}";

        lex::Lexer lexer(body, extensions, sourceLangLevel);
        Parser generated(lexer.lex(nullptr), filePath, extensions, sourceLangLevel);
        std::vector<uptr<Decl>> members;
        generated.parseTypeBody(members, decl.name, jcutils::ClassDeclContext::StaticMember,
            jcutils::MethodDeclContext::Normal);
        for (auto& error : generated.errors)
            noticeError(error);

        const auto end = tokenPointer;
        const auto componentType = [&](size_t index, opt<ArrayDimension>* ellipsis = nullptr)
        {
            tokenPointer = typeStarts[index];
            opt<ArrayDimension> varargs;
            auto type = parseTypeNode({}, &varargs);
            tokenPointer = end;
            if (ellipsis)
                *ellipsis = smove(varargs);
            else if (varargs)
            {
                if (type.objectType != ObjectType::Array)
                {
                    TypeNode array;
                    array.objectType = ObjectType::Array;
                    array.elementType = makeUniq<TypeNode>(smove(type));
                    type = smove(array);
                }
                type.dimensions.push_back(smove(*varargs));
            }
            return type;
        };
        size_t index = 0;
        for (auto& member : members)
        {
            member->range.reset();
            if (auto* field = dynamic_cast<FieldDecl*>(member.get()))
                field->type = componentType(index++);
            else if (auto* method = dynamic_cast<MethodDecl*>(member.get()))
            {
                if (index && method->name == decl.components[index - 1].name && method->parameters.empty())
                    method->returnType = componentType(index - 1);
            }
            else if (auto* ctor = dynamic_cast<ConstructorDecl*>(member.get()))
            {
                for (size_t i = 0; i < ctor->parameters.size(); ++i)
                {
                    ctor->parameters[i]->range.reset();
                    ctor->parameters[i]->type = componentType(i, &ctor->parameters[i]->varargs);
                }
                if (compact)
                {
                    compact->parameters = smove(ctor->parameters);
                    compact->isCompact = false;
                    for (auto& statement : ctor->body->statements)
                        compact->body->statements.push_back(smove(statement));
                    continue;
                }
            }
            decl.members.push_back(smove(member));
        }
    }

    RecordDecl Parser::parseRecordDecl(std::vector<ModifierFlag> modifiers)
    {
        expectKeyword(RECORD);

        RecordDecl decl;
        std::vector<size_t> typeStarts;
        decl.modifiers = smove(modifiers);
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
                typeStarts.push_back(tokenPointer);
                component.type = parseTypeNode({}, &component.varargs);
                if (component.type.objectType == ObjectType::Void)
                {
                    throw ParsingError(ParserExceptionType::VoidAsTypeSpecification,
                        ParserErrorFormat::VoidAsTypeSpecification, typeStart);
                }
                component.name = expectIdentifier().content;
                component.range = rangeFrom(start);
                const bool varargs = component.varargs.has_value();
                decl.components.push_back(smove(component));
                if (varargs)
                {
                    if (checkSymbol(SymbolType::Comma) && peek(1).symbol != SymbolType::RParen)
                    {
                        throw ParsingError(ParserExceptionType::VarargsMustBeLast,
                            ParserErrorFormat::VarargsRecordComponentMustBeLast, peek());
                    }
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
        synthesizeRecord(decl, typeStarts);
        return decl;
    }

    uptr<Decl> Parser::parseNormalClassMember(ustr_view className,
        jcutils::ClassDeclContext classContext, jcutils::MethodDeclContext methodContext,
        std::vector<ModifierFlag> modifiers)
    {
        const bool isAnonymous = classContext == jcutils::ClassDeclContext::Anonymous;
        const bool restrictAnonymousStatics = isAnonymous && !langLevelMeet(LangLevel::Sixteen);
        const bool compactUnit = classContext == jcutils::ClassDeclContext::Compact;
        const bool record = classContext == jcutils::ClassDeclContext::WithinRecord;

        if (modifiers.empty() && checkTypeAlias())
            return parseTypeAlias();

        // Try parse an initializer such as a static block.
        const bool isStatic = modifiers.empty() && checkKeyword(STATIC) && peek(1).symbol == SymbolType::LBrace;
        if (isStatic || checkSymbol(SymbolType::LBrace))
        {
            if (!modifiers.empty() || jcutils::isInterfaceBody(classContext) || compactUnit)
            {
                throw ParsingError(ParserExceptionType::InvalidClassMember,
                    ParserErrorFormat::InvalidClassMember, peek());
            }
            if (isStatic && restrictAnonymousStatics)
            {
                throw ParsingError(ParserExceptionType::StaticMemberInAnonymousClassBeforeJava16,
                    ParserErrorFormat::StaticMemberInAnonymousClassBeforeJava16, peek());
            }
            if (isStatic && !langLevelMeet(LangLevel::Sixteen)
                && (classContext == jcutils::ClassDeclContext::Member || classContext == jcutils::ClassDeclContext::Local))
            {
                throw ParsingError(ParserExceptionType::StaticInitializerInMemberClass,
                    ParserErrorFormat::StaticInitializerInMemberClass, peek());
            }
            if (!isStatic && record)
            {
                throw ParsingError(ParserExceptionType::InstanceMemberNotAllowedInRecord,
                    ParserErrorFormat::InstanceMemberNotAllowedInRecord, peek());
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
                throw ParsingError(ParserExceptionType::StaticMemberInAnonymousClassBeforeJava16,
                    ParserErrorFormat::StaticMemberInAnonymousClassBeforeJava16, peek());
            }
            const auto context = jcutils::isInterfaceBody(classContext)
                ? classContext : jcutils::ClassDeclContext::Member;
            return parseTypeDecl(smove(modifiers), context);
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
                throw ParsingError(ParserExceptionType::ConstructorInAnonymousClass,
                    ParserErrorFormat::ConstructorInAnonymousClass, name);
            }
            if (compactUnit)
            {
                throw ParsingError(ParserExceptionType::ConstructorNotAllowedInContext,
                    ParserErrorFormat::ConstructorNotAllowedInContext, name);
            }
            if (name.content != className)
            {
                throw ParsingError(ParserExceptionType::ConstructorNameMismatch, ParserErrorFormat::ConstructorNameMismatch,
                    name, {name}, {EncodingTool::utf16ToUtf8(className)});
            }
            return makeUniq<ConstructorDecl>(parseConstructorDecl(smove(modifiers), classContext,
                smove(typeParameters), name, compactConstructor));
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
                throw ParsingError(ParserExceptionType::StaticMemberInAnonymousClassBeforeJava16,
                    ParserErrorFormat::StaticMemberInAnonymousClassBeforeJava16, name);
            }
            return makeUniq<MethodDecl>(
                parseMethodDecl(smove(modifiers),
                    methodContext,
                    smove(typeParameters),
                    smove(type),
                    typeStart,
                    name));
        }

        // <T> void method(), field declaration cannot start with <
        if (!typeParameters.empty())
        {
            throw ParsingError(ParserExceptionType::TypeParametersNotAllowedForField,
                ParserErrorFormat::TypeParametersNotAllowedForField, prefixStart);
        }
        // void method(), field declaration cannot have type void
        if (type.objectType == ObjectType::Void)
        {
            throw ParsingError(ParserExceptionType::VoidAsTypeSpecification,
                ParserErrorFormat::VoidAsTypeSpecification, typeStart);
        }
        if (record && !jcutils::haveModifier(modifiers, FlagType::Static))
        {
            throw ParsingError(ParserExceptionType::InstanceMemberNotAllowedInRecord,
                ParserErrorFormat::InstanceMemberNotAllowedInRecord, name);
        }
        return makeUniq<FieldDecl>(parseFieldDecl(smove(modifiers), classContext, smove(type), name));
    }

    FieldDecl Parser::parseFieldDecl(std::vector<ModifierFlag> modifiers, jcutils::ClassDeclContext context,
        TypeNode type, const Token& firstName)
    {
        FieldDecl fieldDecl;
        if (const auto* invalid = jcutils::findInvalidFieldModifier(modifiers, context))
        {
            throw ParsingError(ParserExceptionType::ModifierNotAllowedForField,
                ParserErrorFormat::ModifierNotAllowedForField, invalid->range);
        }
        checkModifierConflicts(modifiers, jcutils::ModifierDeclaration::Field);
        fieldDecl.modifiers = smove(modifiers);

        fieldDecl.type = smove(type);

        const bool requiresConstantInitializer = context == jcutils::ClassDeclContext::Anonymous
            && !langLevelMeet(LangLevel::Sixteen) && jcutils::haveModifier(fieldDecl.modifiers, FlagType::Static);
        if (requiresConstantInitializer && !jcutils::haveModifier(fieldDecl.modifiers, FlagType::Final))
        {
            throw ParsingError(ParserExceptionType::StaticMemberInAnonymousClassBeforeJava16,
                ParserErrorFormat::StaticMemberInAnonymousClassBeforeJava16, firstName);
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
                throw ParsingError(ParserExceptionType::StaticMemberInAnonymousClassBeforeJava16,
                    ParserErrorFormat::StaticMemberInAnonymousClassBeforeJava16, *name);
            }
            if (matchSymbol(SymbolType::Assign))
            {
                variableDeclarator.initializer = parseVariableInitializer();
            }
            else if (jcutils::isInterfaceBody(context))
            {
                throw ParsingError(ParserExceptionType::InterfaceFieldRequiresInitializer,
                    ParserErrorFormat::InterfaceFieldRequiresInitializer, *name);
            }
            variableDeclarator.range = rangeFrom(start);
            fieldDecl.declarators.push_back(smove(variableDeclarator));
            if (!matchSymbol(SymbolType::Comma))
            {
                break;
            }
            name = &expectIdentifier();
        }

        expectSymbol(SymbolType::Semicolon);

        return fieldDecl;
    }

    bool Parser::checkStructureBinding(bool enhancedFor)
    {
        return extensionEnabled(JavacExtension::AllowStructureBinding) && lookAhead([this, enhancedFor]
        {
            matchKeyword(CONST);
            if (peek().content != u"auto" || peek(1).symbol != SymbolType::LBracket)
                return false;
            advance();
            advance();
            do
            {
                if (!matchIdentifier())
                    return false;
            } while (matchSymbol(SymbolType::Comma));
            return matchSymbol(SymbolType::RBracket) && checkSymbol(enhancedFor ? SymbolType::Colon : SymbolType::Assign);
        });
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
        const bool enhancedFor = context == jcutils::VariableDeclContext::EnhancedFor;
        if ((enhancedFor || context == jcutils::VariableDeclContext::Local)
            && checkKeyword(CONST) && checkStructureBinding(enhancedFor))
        {
            ModifierFlag modifier;
            modifier.flagType = FlagType::Final;
            modifier.range = advance().range;
            modifiers.push_back(smove(modifier));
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
                throw ParsingError(ParserExceptionType::ModifierNotAllowedForLocalVariable,
                    ParserErrorFormat::ModifierNotAllowedForLocalVariable, modifier.range);
            }
            if (seenFinal)
            {
                throw ParsingError(ParserExceptionType::DuplicateModifier,
                    ParserErrorFormat::DuplicateModifier, modifier.range);
            }
            seenFinal = true;
        }
        declaration.modifiers = smove(modifiers);

        const Token typeStart = peek();
        const bool binding = (enhancedFor || (consumeSemiColon && context == jcutils::VariableDeclContext::Local))
            && checkStructureBinding(enhancedFor);
        const bool autoType = extensionEnabled(JavacExtension::AllowAutoAsVar) && peek().content == u"auto"
            && (peek(1).canBeIdentifier || (allowUnnamedVariables() && peek(1).keyword == UNDERSCORE));
        const bool inferred = binding || autoType
            || (langLevelMeet(LangLevel::Ten) && checkKeyword(VAR) && peek(1).symbol != SymbolType::Dot);
        const bool tryResource = context == jcutils::VariableDeclContext::TryResource;
        if (inferred)
        {
            declaration.type.objectType = ObjectType::Inferred;
            declaration.type.range = advance().range;
            if (binding)
            {
                const auto suffix = std::to_string(typeStart.range.begin.offsetInFile);
                auto& temporary = declaration.declarators.emplace_back();
                temporary.name = u"cppjavac-structure-" + ustr(suffix.begin(), suffix.end());
                temporary.range = typeStart.range;
                const auto temporaryName = temporary.name;
                expectSymbol(SymbolType::LBracket);
                do
                {
                    const auto& name = expectIdentifier();
                    auto& variable = declaration.declarators.emplace_back();
                    variable.name = name.content;
                    variable.range = name.range;
                    auto component = makeUniq<StructureComponentExpr>();
                    component->name = temporaryName;
                    component->range = name.range;
                    component->index = declaration.declarators.size() - 2;
                    variable.initializer = smove(component);
                } while (matchSymbol(SymbolType::Comma));
                const auto closing = expectSymbol(SymbolType::RBracket).range.end;
                for (std::size_t i = 1; i < declaration.declarators.size(); ++i)
                    static_cast<StructureComponentExpr&>(*declaration.declarators[i].initializer).count
                        = declaration.declarators.size() - 1;
                if (enhancedFor)
                    declaration.range->end = closing;
                else
                {
                    expectSymbol(SymbolType::Assign);
                    declaration.declarators.front().initializer = parseValue();
                    declaration.range->end = expectSymbol(SymbolType::Semicolon).range.end;
                }
                return declaration;
            }
            if (checkSymbol(SymbolType::LBracket) || canBeAnnotation())
            {
                throw ParsingError(ParserExceptionType::ArrayDimensionInInferredVar,
                    ParserErrorFormat::ArrayDimensionInInferredVar, peek());
            }
        }
        else
        {
            declaration.type = parseTypeNode();
            if (declaration.type.objectType == ObjectType::Void)
            {
                throw ParsingError(ParserExceptionType::VoidAsTypeSpecification,
                    ParserErrorFormat::VoidAsTypeSpecification, typeStart);
            }
        }

        do
        {
            const auto start = tokenPointer;
            VariableDeclarator declarator;
            const Token& name = allowUnnamedVariables() && checkKeyword(UNDERSCORE)
                ? advance() : expectIdentifier();
            declarator.name = name.content;
            const Token dimensionsStart = peek();
            declarator.dimensions = parseArrayDimension();
            if (inferred && !declarator.dimensions.empty())
            {
                throw ParsingError(ParserExceptionType::ArrayDimensionInInferredVar,
                    ParserErrorFormat::ArrayDimensionInInferredVar, dimensionsStart);
            }

            if (tryResource && !declarator.dimensions.empty())
            {
                throw ParsingError(ParserExceptionType::ArrayDimensionInTryResource,
                    ParserErrorFormat::ArrayDimensionInTryResource, dimensionsStart);
            }

            if (checkSymbol(SymbolType::Assign))
            {
                if (enhancedFor)
                {
                    throw ParsingError(ParserExceptionType::InitializerNotAllowedForEnhancedFor,
                        ParserErrorFormat::InitializerNotAllowedForEnhancedFor, peek());
                }
                advance();
                if (inferred && checkSymbol(SymbolType::LBrace))
                {
                    throw ParsingError(ParserExceptionType::ArrayInitializerInInferredVar,
                        ParserErrorFormat::ArrayInitializerInInferredVar, peek());
                }
                declarator.initializer = parseVariableInitializer();
            }
            else if (tryResource)
            {
                throw ParsingError(ParserExceptionType::ExpectAssign, ParserErrorFormat::ExpectAssign, peek());
            }
            else if (inferred && !enhancedFor)
            {
                throw ParsingError(ParserExceptionType::ExpectInitializerForInferredVar,
                    ParserErrorFormat::ExpectInitializerForInferredVar, name);
            }

            declarator.range = rangeFrom(start);
            declaration.declarators.push_back(smove(declarator));
            if ((inferred || enhancedFor || tryResource) && checkSymbol(SymbolType::Comma))
            {
                throw ParsingError(ParserExceptionType::MultipleVarDeclarations,
                    ParserErrorFormat::MultipleVarDeclarations, peek());
            }
        } while (matchSymbol(SymbolType::Comma));

        declaration.range->end = declaration.declarators.back().range->end;
        if (consumeSemiColon)
        {
            declaration.range->end = expectSymbol(SymbolType::Semicolon).range.end;
        }
        return declaration;
    }

    uptr<InitializerDecl> Parser::parseInitializerDecl()
    {
        const auto start = tokenPointer;
        InitializerDecl decl;
        decl.isStatic = matchKeyword(STATIC);
        decl.body = parseBlock();
        decl.range = rangeFrom(start);
        return makeUniq<InitializerDecl>(smove(decl));
    }

    MethodDecl Parser::parseMethodDecl(std::vector<ModifierFlag> modifiers,
        jcutils::MethodDeclContext context, std::vector<GenericParameter> typeParameters,
        TypeNode returnType, const Token& returnTypeStart, const Token& name)
    {
        MethodDecl methodDecl;
        if (const auto* invalid = jcutils::findInvalidMethodModifier(modifiers, context, sourceLangLevel))
        {
            throw ParsingError(ParserExceptionType::ModifierNotAllowedForMethod,
                ParserErrorFormat::ModifierNotAllowedForMethod, invalid->range);
        }
        checkModifierConflicts(modifiers, jcutils::ModifierDeclaration::Method);
        const auto abstractModifier = std::ranges::find(modifiers, FlagType::Abstract, &ModifierFlag::flagType);
        const bool isAbstract = abstractModifier != modifiers.end();
        if (isAbstract && context == jcutils::MethodDeclContext::Normal)
        {
            throw ParsingError(ParserExceptionType::AbstractMethodInNonAbstractClass,
                ParserErrorFormat::AbstractMethodInNonAbstractClass, abstractModifier->range);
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
        methodDecl.modifiers = smove(modifiers);
        if (annotationElement && !typeParameters.empty())
        {
            throw ParsingError(ParserExceptionType::TypeParametersNotAllowedForAnnotationElement,
                ParserErrorFormat::TypeParametersNotAllowedForAnnotationElement, returnTypeStart);
        }
        methodDecl.typeParameters = smove(typeParameters);
        methodDecl.returnType = smove(returnType);
        methodDecl.name = name.content;

        expectSymbol(SymbolType::LParen);
        const Token firstParameter = peek();
        methodDecl.parameters = parseMethodParameters(&methodDecl.receiverParam);
        if (methodDecl.receiverParam && (annotationElement || isStatic || methodDecl.receiverParam->qualifier))
        {
            throw ParsingError(ParserExceptionType::ReceiverParameterNotAllowed,
                ParserErrorFormat::ReceiverParameterNotAllowed, methodDecl.receiverParam->range);
        }
        if (annotationElement && !methodDecl.parameters.empty())
        {
            throw ParsingError(ParserExceptionType::ExpectSymbol,
                ParserErrorFormat::AnnotationElementHasParameters, firstParameter);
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
                throw ParsingError(ParserExceptionType::InvalidAnnotationElementType,
                    ParserErrorFormat::InvalidAnnotationElementType, returnTypeStart);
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
            throw ParsingError(ParserExceptionType::ConstructorNotAllowedInContext,
                ParserErrorFormat::ConstructorNotAllowedInContext, name);
        }

        ConstructorDecl methodDecl;
        if (const auto* invalid = jcutils::findInvalidConstructorModifier(modifiers))
        {
            throw ParsingError(ParserExceptionType::ModifierNotAllowedForConstructor,
                ParserErrorFormat::ModifierNotAllowedForConstructor, invalid->range);
        }
        checkModifierConflicts(modifiers, jcutils::ModifierDeclaration::Constructor);
        methodDecl.modifiers = smove(modifiers);

        methodDecl.typeParameters = smove(typeParameters);
        methodDecl.name = name.content;
        methodDecl.isCompact = compact;

        if (context == jcutils::ClassDeclContext::WithinEnum
            && (jcutils::haveModifier(methodDecl.modifiers, FlagType::Public)
                || jcutils::haveModifier(methodDecl.modifiers, FlagType::Protected)))
        {
            throw ParsingError(ParserExceptionType::ModifierNotAllowedForConstructor,
                ParserErrorFormat::ModifierNotAllowedForConstructor, name);
        }
        if (compact)
        {
            if (!methodDecl.typeParameters.empty())
            {
                throw ParsingError(ParserExceptionType::InvalidClassMember,
                    ParserErrorFormat::InvalidClassMember, name);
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
                throw ParsingError(ParserExceptionType::ReceiverParameterNotAllowed,
                    ParserErrorFormat::ReceiverParameterNotAllowed, receiver->range);
            }
        }

        if (matchKeyword(THROWS))
        {
            methodDecl.thrownTypes = parseTypeList(ParserExceptionType::InvalidThrowsType);
        }

        methodDecl.body = parseBlock(true);

        return methodDecl;
    }

    std::vector<uptr<ParameterDecl>> Parser::parseMethodParameters(
        opt<ReceiverParameter>* receiver, bool lambda)
    {
        std::vector<uptr<ParameterDecl>> decls;
        opt<bool> inferredLambda;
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
                    modifier.annotation = smove(annotation);
                    parameter->modifiers.push_back(smove(modifier));
                }

                if (checkKeyword(FINAL))
                {
                    if (seenFinal)
                    {
                        throw ParsingError(ParserExceptionType::DuplicateFinalInParameterTypeSpecification,
                            ParserErrorFormat::DuplicateFinalInParameterTypeSpecification, peek());
                    }
                    seenFinal = true;
                    ModifierFlag modifier;
                    modifier.range = advance().range;
                    modifier.flagType = FlagType::Final;
                    parameter->modifiers.push_back(smove(modifier));
                }
            }

            const Token typeStart = peek();
            const bool inferred = lambda && ((langLevelMeet(LangLevel::Eleven) && checkKeyword(VAR))
                || (extensionEnabled(JavacExtension::AllowAutoAsVar) && peek().content == u"auto"
                    && peek(1).canBeIdentifier));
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
                throw ParsingError(ParserExceptionType::InvalidInferredVariableDeclaration,
                    ParserErrorFormat::InvalidInferredVariableDeclaration, typeStart);
            }
            inferredLambda = inferred;
            if (parameter->type->objectType == ObjectType::Void)
            {
                throw ParsingError(ParserExceptionType::VoidAsTypeSpecification,
                    ParserErrorFormat::VoidAsTypeSpecification, typeStart);
            }
            if (checkKeyword(THIS) || (checkIdentifier() && peek(1).symbol == SymbolType::Dot
                && peek(2).keyword == THIS))
            {
                ReceiverParameter parameterDecl;
                if (!checkKeyword(THIS))
                {
                    parameterDecl.qualifier = expectIdentifier().content;
                    expectSymbol(SymbolType::Dot);
                }
                expectKeyword(THIS);
                parameterDecl.range = rangeFrom(start);
                if (!receiver || !decls.empty() || *receiver || seenFinal || parameter->varargs
                    || !jcutils::isActualClass(*parameter->type))
                {
                    throw ParsingError(ParserExceptionType::ReceiverParameterNotAllowed,
                        ParserErrorFormat::ReceiverParameterNotAllowed, parameterDecl.range);
                }
                parameterDecl.type = smove(*parameter->type);
                attachTypeAnnotations(parameterDecl.type, parameter->modifiers);
                receiver->emplace(smove(parameterDecl));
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
                throw ParsingError(ParserExceptionType::ArrayDimensionInInferredVar,
                    ParserErrorFormat::ArrayDimensionInInferredVar, rangeFrom(start));
            }
            if (!lambda && extensionEnabled(JavacExtension::AllowDefaultParameters) && matchSymbol(SymbolType::Assign))
            {
                parameter->defaultValue = parseVariableInitializer();
            }

            parameter->range = rangeFrom(start);
            const bool isVarargs = parameter->varargs.has_value();
            decls.push_back(smove(parameter));
            if (isVarargs)
            {
                if (checkSymbol(SymbolType::Comma) && peek(1).symbol != SymbolType::RParen)
                {
                    throw ParsingError(ParserExceptionType::VarargsMustBeLast, ParserErrorFormat::VarargsMustBeLast, peek());
                }
                break;
            }
        } while (matchSymbol(SymbolType::Comma));

        expectSymbol(SymbolType::RParen);
        return decls;
    }
} // javac::ast
