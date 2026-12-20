//
// Created by NHCM on 2026/12/13.
//

#include "BCAssembler.h"

#include "ClassFileGenerator.h"
#include "inst/InstAssembler.h"
#include <algorithm>
#include "main/util/DataUtil.h"
#include <stdexcept>

namespace javac::bc
{
    BCAssembler::BCAssembler(const symbolic::SymbolicAST& ast, opt<LangLevel> target)
        : targetLevel(target.value_or(ast.targetLevel)), ast(ast)
    {
    }

    AttributeInfo BCAssembler::generateCodes(const symbolic::MethodDecl& method, ClassFileGenerator& generator)
    {
        const auto& symbol = *method.symbol;
        const auto& executable = std::get<semantic::ExecutableSymbol>(symbol.data);
        const bool isStatic = jcutils::contains(symbol.modifiers, FlagType::Static);
        InstAssembler assembler(*this, generator, isStatic);
        for (const semantic::SymbolId parameter : executable.parameters)
        {
            assembler.allocateLocal(parameter);
        }

        if (!assembler.processBlock(*method.body, executable.returnType))
        {
            if (!isVoid(executable.returnType))
                throw std::logic_error("Non-void method reached the end of its body");
            assembler.emit(Opcode::RETURN);
        }

        assembler.finishJumps();
        return generator.makeCodeAttribute(
            assembler.maxStack,
            assembler.maxLocals,
            assembler.bytes(),
            assembler.attributes,
            assembler.exceptionTables);
    }

    void BCAssembler::processField(const symbolic::FieldDecl& field, ClassFileGenerator& generator)
    {
        for (const auto& declarator : field.declarators)
        {
            const auto& symbol = *declarator->symbol;
            const auto& variable = std::get<semantic::VariableSymbol>(symbol.data);

            std::vector<AttributeInfo> attributes;

            auto flags = makeFieldAccessFlags(symbol.modifiers);
            if (variable.kind == semantic::VariableKind::EnumConstant)
                flags |= static_cast<uint16_t>(FieldAccessFlag::ENUM);
            generator.addField(symbol.name, getDescriptor(variable.type), flags, attributes);
        }
    }

    void BCAssembler::processMethod(const symbolic::MethodDecl& method, ClassFileGenerator& generator)
    {
        const auto& symbol = *method.symbol;
        const auto& execSymbol = std::get<semantic::ExecutableSymbol>(symbol.data);

        std::vector<AttributeInfo> attributes;

        if (method.defaultValue)
        {
            //TODO: if there is default value
        }

        if (method.body)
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
        generator.addMethod(symbol.name, getDescriptor(execSymbol), flags, attributes);
    }

    void BCAssembler::processConstructor(const symbolic::ConstructorDecl& constructor, ClassFileGenerator& generator)
    {

    }

    void BCAssembler::processInitializer(const symbolic::InitializerDecl& initializer, ClassFileGenerator& generator)
    {

    }

    void BCAssembler::processType(const symbolic::TypeDecl& typeDecl)
    {
        const auto& symbol = *typeDecl.symbol;
        const auto id = symbol.id;
        const auto& type = std::get<semantic::TypeSymbol>(symbol.data);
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
                const bool hasConstantBody = std::ranges::any_of(typeDecl.members, [&](const auto& member)
                {
                    const auto* nested = dynamic_cast<const symbolic::ClassDecl*>(member.get());
                    if (!nested)
                        return false;
                    const auto super = std::get<semantic::TypeSymbol>(nested->symbol->data).superclass;
                    if (super == semantic::TypeId::Invalid)
                        return false;
                    const auto* declared = std::get_if<semantic::DeclaredType>(&requireType(super));
                    return declared && declared->declaration == id;
                });
                if (!hasConstantBody)
                    flags |= makeClassAccessFlags({}, {ClassAccessFlag::FINAL});
                if (std::ranges::any_of(typeDecl.members, [&](const auto& member)
                {
                    const auto* method = dynamic_cast<const symbolic::MethodDecl*>(member.get());
                    return method && jcutils::contains(method->symbol->modifiers, FlagType::Abstract);
                }))
                    flags |= makeClassAccessFlags({}, {ClassAccessFlag::ABSTRACT});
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

        ClassFileGenerator generator(targetLevel);
        generator.defineClass(name, flags, superName);
        for (const semantic::TypeId interfaceType : type.interfaces)
        {
            generator.addInterface(getClassName(interfaceType));
        }

        for (const auto& member : typeDecl.members)
        {
            if (const auto* field = dynamic_cast<const symbolic::FieldDecl*>(member.get()))
                processField(*field, generator);
            else if (const auto* method = dynamic_cast<const symbolic::MethodDecl*>(member.get()))
                processMethod(*method, generator);
            else if (const auto* constructor = dynamic_cast<const symbolic::ConstructorDecl*>(member.get()))
                processConstructor(*constructor, generator);
            else if (const auto* initializer = dynamic_cast<const symbolic::InitializerDecl*>(member.get()))
                processInitializer(*initializer, generator);
            else if (const auto* nested = dynamic_cast<const symbolic::TypeDecl*>(member.get()))
                processType(*nested);
        }

        const Path outputPath{fs::path(name + u".class")};
        if (!results.try_emplace(outputPath, smove(generator.getClassFile())).second)
        {
            throw std::logic_error("Duplicate class output: " + outputPath.string());
        }
    }

    void BCAssembler::processCompilationUnit(const symbolic::CompilationUnit& compilationUnit)
    {
        for (const auto& declaration : compilationUnit.decls)
            if (const auto* type = dynamic_cast<const symbolic::TypeDecl*>(declaration.get()))
                processType(*type);
    }

    std::map<Path, ClassFile> BCAssembler::assemble()
    {
        results.clear();

        for (const auto& [file, unit] : ast.units)
        {
            processCompilationUnit(unit);
        }

        return smove(results);
    }
} // javac
