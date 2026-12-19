//
// Created by NHCM on 2026/12/13.
//

#include "BCAssembler.h"

#include "ClassFileGenerator.h"
#include "InstAssembler.h"
#include <algorithm>
#include "main/util/DataUtil.h"
#include <stdexcept>

namespace javac::bc
{
    BCAssembler::BCAssembler(const std::map<Path, ast::ParserResult>& parserResults, const semantic::SemanticResult& semanticResult, LangLevel sourceLevel)
    : parserResults(parserResults), semantics(semanticResult), targetLevel(sourceLevel)
    {
        for (const auto& entry : parserResults)
        {
            if (!entry.second.errors.empty())
            {
                throw std::invalid_argument("Compilation unit of file \"" + entry.first.string() + "\" contains invalid AST tree");
            }
        }
        if (!semanticResult.errors.empty())
        {
            throw std::invalid_argument("Semantic analyzing of this compile failed and cannot continue");
        }
    }

    AttributeInfo BCAssembler::generateCodes(const ast::MethodDecl* method, ClassFileGenerator& generator)
    {
        const auto id = semantics.requireDeclarationId(*method);
        const auto& symbol = semantics.requireSymbol(id);
        const auto& executable = semantics.requireExecutable(id);
        const bool isStatic = jcutils::contains(symbol.modifiers, FlagType::Static);
        InstAssembler assembler(*this, generator, isStatic);
        for (const semantic::SymbolId parameter : executable.parameters)
        {
            assembler.allocateLocal(parameter);
        }

        assembler.processBlock(method->body.get());
        const auto* returnType = std::get_if<semantic::SpecialType>(&semantics.requireType(executable.returnType));
        if (!returnType || *returnType != semantic::SpecialType::Void)
        {
            throw std::logic_error("Generating a value return is not implemented");
        }
        assembler.emit(Opcode::RETURN);

        return generator.makeCodeAttribute(
            assembler.maxStack,
            assembler.maxLocals,
            assembler.bytes(),
            assembler.attributes,
            assembler.exceptionTables);
    }

    void BCAssembler::processField(const ast::FieldDecl* field, ClassFileGenerator& generator)
    {
        for (const auto& declarator : field->declarators)
        {
            const auto id = semantics.requireDeclarationId(declarator);
            const auto& symbol = semantics.requireSymbol(id);
            const auto& variable = semantics.requireVariable(id);

            std::vector<AttributeInfo> attributes;

            auto flags = makeFieldAccessFlags(symbol.modifiers);
            if (variable.kind == semantic::VariableKind::EnumConstant)
                flags |= static_cast<uint16_t>(FieldAccessFlag::ENUM);
            generator.addField(symbol.name, getDescriptor(variable.type), flags, attributes);
        }
    }

    void BCAssembler::processMethod(const ast::MethodDecl* method, ClassFileGenerator& generator)
    {
        const auto id = semantics.requireDeclarationId(*method);
        const auto& symbol = semantics.requireSymbol(id);
        const auto& execSymbol = semantics.requireExecutable(id);

        std::vector<AttributeInfo> attributes;

        if (method->defaultValue != nullptr)
        {
            //TODO: if there is default value
        }

        if (method->body != nullptr)
        {
            attributes.push_back(generateCodes(method, generator));
        }

        if (auto exceptions = makeExceptionsAttribute(execSymbol, generator))
        {
            attributes.push_back(smove(*exceptions));
        }

        uint16_t flags = makeMethodAccessFlags(symbol.modifiers, targetLevel);
        if (execSymbol.isVarargs)
        {
            flags |= static_cast<uint16_t>(MethodAccessFlag::VARARGS);
        }
        if (execSymbol.isBridge)
            flags |= static_cast<uint16_t>(MethodAccessFlag::BRIDGE) | static_cast<uint16_t>(MethodAccessFlag::SYNTHETIC);
        generator.addMethod(method->name, getDescriptor(execSymbol), flags, attributes);
    }

    void BCAssembler::processConstructor(const ast::ConstructorDecl* constructor, ClassFileGenerator& generator)
    {

    }

    void BCAssembler::processInitializer(const ast::InitializerDecl* initializer, ClassFileGenerator& generator)
    {

    }

    void BCAssembler::processType(const ast::TypeDecl& typeDecl)
    {
        const auto id = semantics.requireDeclarationId(typeDecl);
        const auto& symbol = semantics.requireSymbol(id);
        const auto& type = semantics.requireTypeSymbol(id);
        const ustr name = internalClassName(type);

        uint16_t flags = makeClassAccessFlags(symbol.modifiers);
        ustr superName;
        switch (type.kind)
        {
            case semantic::TypeDeclarationKind::Interface:
            case semantic::TypeDeclarationKind::Annotation:
                flags |= makeClassAccessFlags({}, {ClassAccessFlag::INTERFACE, ClassAccessFlag::ABSTRACT});
                if (type.kind == semantic::TypeDeclarationKind::Annotation)
                {
                    flags |= makeClassAccessFlags({}, {ClassAccessFlag::ANNOTATION});
                }
                superName = JVM_OBJECT_CLASS;
                break;
            case semantic::TypeDeclarationKind::Enum:
            {
                flags |= makeClassAccessFlags({}, {ClassAccessFlag::ENUM, ClassAccessFlag::SUPER});
                const auto& enumDecl = dynamic_cast<const ast::EnumDecl&>(typeDecl);
                if (std::ranges::none_of(enumDecl.constants, [](const ast::EnumConstantDecl& constant)
                {
                    return constant.members.has_value();
                }))
                {
                    flags |= makeClassAccessFlags({}, {ClassAccessFlag::FINAL});
                }
                if (std::ranges::any_of(typeDecl.members, [](const auto& member)
                {
                    const auto* method = dynamic_cast<const ast::MethodDecl*>(member.get());
                    return method && std::ranges::any_of(method->modifiers, [](const ast::ModifierFlag& modifier)
                    {
                        return modifier.flagType == FlagType::Abstract;
                    });
                }))
                {
                    flags |= makeClassAccessFlags({}, {ClassAccessFlag::ABSTRACT});
                }
                break;
            }
            case semantic::TypeDeclarationKind::Record:
                flags |= makeClassAccessFlags({}, {ClassAccessFlag::FINAL, ClassAccessFlag::SUPER});
                break;
            case semantic::TypeDeclarationKind::Class:
                flags |= makeClassAccessFlags({}, {ClassAccessFlag::SUPER});
                break;
        }
        if (type.superclass != semantic::TypeId::Invalid)
        {
            superName = getClassName(type.superclass);
        }
        else if (name != JVM_OBJECT_CLASS && superName.empty())
        {
            throw std::logic_error("Missing superclass for class file");
        }

        ClassFileGenerator generator(targetLevel);
        generator.defineClass(name, flags, superName);
        for (const semantic::TypeId interfaceType : type.interfaces)
        {
            generator.addInterface(getClassName(interfaceType));
        }

        for (const auto& member : typeDecl.members)
        {
            if (const auto* fieldDecl = dynamic_cast<const ast::FieldDecl*>(member.get()))
            {
                processField(fieldDecl, generator);
                continue;
            }
            if (const auto* methodDecl = dynamic_cast<const ast::MethodDecl*>(member.get()))
            {
                processMethod(methodDecl, generator);
                continue;
            }
            if (const auto* constructorDecl = dynamic_cast<const ast::ConstructorDecl*>(member.get()))
            {
                processConstructor(constructorDecl, generator);
                continue;
            }
            if (const auto* initializerDecl = dynamic_cast<const ast::InitializerDecl*>(member.get()))
            {
                processInitializer(initializerDecl, generator);
                continue;
            }
            if (const auto* nested = dynamic_cast<const ast::TypeDecl*>(member.get()))
            {
                processType(*nested);
            }
        }

        const Path outputPath{fs::path(name + u".class")};
        if (!results.try_emplace(outputPath, smove(generator.getClassFile())).second)
        {
            throw std::logic_error("Duplicate class output: " + outputPath.string());
        }
    }

    void BCAssembler::processCompilationUnit(const ast::CompilationUnit& compilationUnit)
    {
        for (const auto& decl : compilationUnit.decls)
        {
            if (const auto* typeDecl = dynamic_cast<const ast::TypeDecl*>(decl.get()))
            {
                processType(*typeDecl);
            }
        }
    }

    std::map<Path, ClassFile> BCAssembler::assemble()
    {
        results.clear();

        for (const auto& entry : parserResults)
        {
            processCompilationUnit(entry.second.compilationUnit);
        }

        return smove(results);
    }
} // javac
