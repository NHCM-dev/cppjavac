//
// Created by NHCM on 2026/12/13.
//

#include "BCAssembler.h"

#include "ClassFileGenerator.h"
#include "inst/InstAssembler.h"
#include <algorithm>
#include "main/core/def/GeneratedNames.h"
#include "main/tool/EncodingTool.h"
#include "main/util/DataUtil.h"
#include <stdexcept>

namespace javac::bc
{
    namespace
    {
        bool generatedName(ustr_view name)
        {
            return name.starts_with(u"cppjavac-");
        }
    }

    BCAssembler::BCAssembler(const symbolic::SymbolicAST& ast, opt<LangLevel> target, std::set<DebugInfo> debug,
        std::set<JavacOptimization> optimizations)
        : targetLevel(target.value_or(ast.targetLevel)), ast(ast), debugInfo(smove(debug)),
          optimizations(smove(optimizations))
    {
        for (const auto& [id, symbol] : ast.symbols)
            if (const auto* type = std::get_if<semantic::TypeSymbol>(&symbol.data))
                classes.try_emplace(internalClassName(*type), &symbol);
    }

    AttributeInfo BCAssembler::generateCodes(const symbolic::BlockStatement& body, const symbolic::Symbol& symbol,
        ClassFileGenerator& generator)
    {
        const auto& executable = std::get<semantic::ExecutableSymbol>(symbol.data);
        const bool isStatic = jcutils::contains(symbol.modifiers, FlagType::Static);
        const bool constructor = executable.kind == semantic::ExecutableKind::Constructor;
        const auto receiverClass = isStatic ? ustr{} : internalClassName(requireTypeSymbol(symbol.owner));
        const auto generate = [&](bool wideBranches, bool guardConstantEdges)
        {
            InstAssembler assembler(*this, generator, symbol.owner, receiverClass,
                constructor && receiverClass != JVM_OBJECT_CLASS, wideBranches, guardConstantEdges);
            assembler.returnType = constructor ? semantic::TypeId::Invalid : executable.returnType;
            for (const semantic::SymbolId parameter : executable.parameters)
            {
                assembler.allocateLocal(parameter);
                assembler.markLocalInitialized(parameter);
                assembler.recordDebugLocal(parameter);
            }
            assembler.recordLine(body);
            assembler.processBlock(body, true);
            assembler.finishJumps();
            assembler.finishDebugInfo(receiverClass);
            addTypeAnnotations(assembler.codeTypeAnnotations, generator, assembler.attributes);
            return generator.makeCodeAttribute(assembler.maxStack, assembler.maxLocals, assembler.bytes(),
                assembler.attributes, assembler.exceptionTables);
        };
        try
        {
            bool wideBranches = false;
            bool guardConstantEdges = false;
            for (;;)
            {
                try
                {
                    return generate(wideBranches, guardConstantEdges);
                }
                catch (const InstAssembler::WideBranchRequired&)
                {
                    wideBranches = true;
                }
                catch (const InstAssembler::ConstantEdgeNeedsGuard&)
                {
                    guardConstantEdges = true;
                }
            }
        }
        catch (const std::out_of_range&)
        {
            throw std::logic_error(EncodingTool::utf16ToUtf8(symbol.qualifiedName)
                + ": internal compiler error during bytecode generation (missing binding or invalid index)");
        }
        catch (const std::exception& error)
        {
            throw std::logic_error(EncodingTool::utf16ToUtf8(symbol.qualifiedName) + ": " + error.what());
        }
    }

    void BCAssembler::processField(const symbolic::FieldDecl& field, ClassFileGenerator& generator)
    {
        for (const auto& declarator : field.declarators)
        {
            const auto& symbol = *declarator->symbol;
            const auto& variable = std::get<semantic::VariableSymbol>(symbol.data);

            std::vector<AttributeInfo> attributes;
            if (variable.constantValue && jcutils::contains(symbol.modifiers, FlagType::Static)
                && jcutils::contains(symbol.modifiers, FlagType::Final))
            {
                const auto index = std::visit([&](const auto& value) -> uint16_t
                {
                    using T = std::decay_t<decltype(value)>;
                    if constexpr (std::is_same_v<T, ustr>) return generator.addString(value);
                    else if constexpr (std::is_same_v<T, jlong>) return generator.addLong(value);
                    else if constexpr (std::is_same_v<T, jfloat>) return generator.addFloat(value);
                    else if constexpr (std::is_same_v<T, jdouble>) return generator.addDouble(value);
                    else return generator.addInteger(static_cast<jint>(value));
                }, *variable.constantValue);
                attributes.push_back(generator.makeConstantValueAttribute(index));
            }
            const auto descriptor = getDescriptor(variable.type);
            const auto signature = getSignature(variable.type);
            if (signature != descriptor)
                attributes.push_back(generator.makeSignatureAttribute(signature));
            addAnnotations(getAnnotations(field.modifiers, u"FIELD"), generator, attributes);
            std::vector<TypeAnnotationEntry> typeAnnotations;
            collectTypeAnnotations(typeAnnotations, {TypeAnnotationKind::Field}, field.declaredType.get(),
                declarator->dimensions, field.modifiers);
            addTypeAnnotations(typeAnnotations, generator, attributes);

            auto flags = makeFieldAccessFlags(symbol.modifiers);
            if (variable.kind == semantic::VariableKind::EnumConstant)
                flags |= static_cast<uint16_t>(FieldAccessFlag::ENUM);
            if (generatedName(symbol.name))
                flags |= static_cast<uint16_t>(FieldAccessFlag::SYNTHETIC);
            generator.addField(symbol.name, descriptor, flags, smove(attributes));
        }
    }

    void BCAssembler::processMethod(const symbolic::MethodDecl& method, ClassFileGenerator& generator)
    {
        const auto& symbol = *method.symbol;
        const auto& execSymbol = std::get<semantic::ExecutableSymbol>(symbol.data);

        std::vector<AttributeInfo> attributes;

        if (method.defaultValue)
        {
            HexGenerator value;
            writeAnnotationValue(value, *method.defaultValue, execSymbol.returnType, generator);
            attributes.push_back(generator.makeAttribute(AttributeType::AnnotationDefault, value.bytes()));
        }

        if (method.body)
        {
            attributes.push_back(generateCodes(*method.body, symbol, generator));
        }

        if (auto exceptions = makeExceptionsAttribute(execSymbol, generator))
        {
            attributes.push_back(smove(*exceptions));
        }
        addExecutableSignature(execSymbol, generator, attributes);
        addAnnotations(getAnnotations(method.modifiers, u"METHOD"), generator, attributes);
        addParameterAnnotations(method, generator, attributes);
        addExecutableTypeAnnotations(method, generator, attributes);

        uint16_t flags = makeMethodAccessFlags(symbol.modifiers, targetLevel);
        if (execSymbol.isVarargs)
        {
            flags |= static_cast<uint16_t>(MethodAccessFlag::VARARGS);
        }
        if (execSymbol.isBridge)
            flags |= static_cast<uint16_t>(MethodAccessFlag::BRIDGE) | static_cast<uint16_t>(MethodAccessFlag::SYNTHETIC);
        if (generatedName(symbol.name))
            flags |= static_cast<uint16_t>(MethodAccessFlag::SYNTHETIC);
        generator.addMethod(symbol.name, getDescriptor(execSymbol), flags, attributes);
    }

    void BCAssembler::processConstructor(const symbolic::ConstructorDecl& constructor, ClassFileGenerator& generator)
    {
        const auto& symbol = *constructor.symbol;
        const auto& executable = std::get<semantic::ExecutableSymbol>(symbol.data);
        std::vector<AttributeInfo> attributes;
        attributes.push_back(generateCodes(*constructor.body, symbol, generator));
        if (auto exceptions = makeExceptionsAttribute(executable, generator))
            attributes.push_back(smove(*exceptions));
        addExecutableSignature(executable, generator, attributes);
        addAnnotations(getAnnotations(constructor.modifiers, u"CONSTRUCTOR"), generator, attributes);
        addParameterAnnotations(constructor, generator, attributes);
        addExecutableTypeAnnotations(constructor, generator, attributes);
        if (requireTypeSymbol(symbol.owner).kind == semantic::TypeDeclarationKind::Record)
        {
            std::vector<MethodParameterEntry> names;
            for (const auto id : executable.parameters)
                names.push_back({generator.addUtf8(requireSymbol(id).name), 0});
            if (!names.empty())
                attributes.push_back(generator.makeMethodParametersAttribute(names));
        }
        auto flags = makeMethodAccessFlags(symbol.modifiers, targetLevel);
        if (executable.isVarargs)
            flags |= static_cast<uint16_t>(MethodAccessFlag::VARARGS);
        generator.addMethod(INIT_METHOD, getDescriptor(executable), flags, smove(attributes));
    }

    void BCAssembler::processInitializer(const symbolic::InitializerDecl& initializer, ClassFileGenerator& generator)
    {
        if (initializer.isStatic)
        {
            std::vector<AttributeInfo> attributes;
            attributes.push_back(generateCodes(*initializer.body, *initializer.symbol, generator));
            generator.addMethod(CLINIT_METHOD, u"()V", static_cast<uint16_t>(MethodAccessFlag::STATIC), smove(attributes));
        }
    }

    void BCAssembler::processType(const symbolic::TypeDecl& typeDecl, const Path& file, const Path& directory)
    {
        const auto& symbol = *typeDecl.symbol;
        const auto id = symbol.id;
        const auto& type = std::get<semantic::TypeSymbol>(symbol.data);
        const ustr name = internalClassName(type);

        uint16_t flags = makeClassAccessFlags(symbol.modifiers);
        if (jcutils::contains(symbol.modifiers, FlagType::Protected))
            flags |= static_cast<uint16_t>(ClassAccessFlag::PUBLIC);
        if (generatedName(symbol.name))
            flags |= static_cast<uint16_t>(ClassAccessFlag::SYNTHETIC);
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
        if (!type.permittedSubtypes.empty())
        {
            HexGenerator permitted;
            permitted.writeU2(static_cast<uint16_t>(type.permittedSubtypes.size()));
            for (const auto child : type.permittedSubtypes)
                permitted.writeU2(generator.addClass(internalClassName(requireTypeSymbol(child))));
            generator.addAttribute(generator.makeAttribute(AttributeType::PermittedSubclasses, permitted.bytes()));
        }
        for (const semantic::TypeId interfaceType : type.interfaces)
        {
            generator.addInterface(getClassName(interfaceType));
        }
        if (debugInfo.contains(DebugInfo::Source))
            generator.addAttribute(generator.makeSourceFileAttribute(file.filename().u16string()));
        std::vector<AttributeInfo> annotations;
        addAnnotations(getAnnotations(typeDecl.modifiers,
            type.kind == semantic::TypeDeclarationKind::Annotation ? u"ANNOTATION_TYPE" : u"TYPE"), generator, annotations);
        std::vector<TypeAnnotationEntry> typeAnnotations;
        const auto addInterfaces = [&](const auto& interfaces)
        {
            for (std::size_t i = 0; i < interfaces.size(); ++i)
                collectTypeAnnotations(typeAnnotations, {TypeAnnotationKind::Supertype, static_cast<uint16_t>(i)},
                    interfaces[i].get());
        };
        if (const auto* declaration = dynamic_cast<const symbolic::ClassDecl*>(&typeDecl))
        {
            collectTypeParameters(typeAnnotations, declaration->typeParameters, false);
            collectTypeAnnotations(typeAnnotations, {TypeAnnotationKind::Supertype, UINT16_MAX}, declaration->superClass.get());
            addInterfaces(declaration->interfaces);
        }
        else if (const auto* declaration = dynamic_cast<const symbolic::InterfaceDecl*>(&typeDecl))
        {
            collectTypeParameters(typeAnnotations, declaration->typeParameters, false);
            addInterfaces(declaration->superInterfaces);
        }
        else if (const auto* declaration = dynamic_cast<const symbolic::EnumDecl*>(&typeDecl))
            addInterfaces(declaration->interfaces);
        else if (const auto* declaration = dynamic_cast<const symbolic::RecordDecl*>(&typeDecl))
        {
            collectTypeParameters(typeAnnotations, declaration->typeParameters, false);
            addInterfaces(declaration->interfaces);
            HexGenerator record;
            record.writeU2(static_cast<uint16_t>(declaration->components.size()));
            for (const auto& component : declaration->components)
            {
                const auto& componentName = component->symbol ? component->symbol->name : component->name;
                const symbolic::VariableDeclarator* field = nullptr;
                for (const auto& member : declaration->members)
                    if (const auto* fields = dynamic_cast<const symbolic::FieldDecl*>(member.get()))
                        for (const auto& variable : fields->declarators)
                            if (variable->symbol->name == componentName)
                                field = variable.get();
                if (!field)
                    throw std::logic_error("Missing record component field");
                const auto fieldType = std::get<semantic::VariableSymbol>(field->symbol->data).type;
                const auto descriptor = getDescriptor(fieldType);
                const auto componentSignature = getSignature(fieldType);
                record.writeU2(generator.addUtf8(componentName));
                record.writeU2(generator.addUtf8(descriptor));
                std::vector<AttributeInfo> attributes;
                if (descriptor != componentSignature)
                    attributes.push_back(generator.makeSignatureAttribute(componentSignature));
                std::vector<const symbolic::Annotation*> applicable;
                std::vector<TypeAnnotationEntry> uses;
                for (const auto& annotation : component->annotations)
                {
                    if (canAnnotate(*annotation, u"RECORD_COMPONENT"))
                        applicable.push_back(annotation.get());
                    if (canAnnotate(*annotation, u"TYPE_USE"))
                        uses.push_back({{TypeAnnotationKind::Field}, {}, annotation.get()});
                }
                collectTypeAnnotations(uses, {TypeAnnotationKind::Field}, component->declaredType.get());
                addTypeAnnotations(uses, generator, attributes);
                addAnnotations(applicable, generator, attributes);
                record.writeU2(static_cast<uint16_t>(attributes.size()));
                for (const auto& attribute : attributes)
                {
                    record.writeU2(attribute.nameIndex);
                    record.writeU4(static_cast<uint32_t>(attribute.bytes().size()));
                    record.writeBytes(attribute.bytes());
                }
            }
            generator.addAttribute(generator.makeAttribute(AttributeType::Record, record.bytes()));
        }
        addTypeAnnotations(typeAnnotations, generator, annotations);
        for (auto& attribute : annotations)
            generator.addAttribute(smove(attribute));
        auto signature = getTypeParametersSignature(type.typeParameters);
        auto erasedSignature = u"L" + superName + u";";
        signature += type.superclass != semantic::TypeId::Invalid
            ? getSignature(type.superclass) : erasedSignature;
        for (const auto interfaceType : type.interfaces)
        {
            signature += getSignature(interfaceType);
            erasedSignature += getDescriptor(interfaceType);
        }
        if (signature != erasedSignature)
            generator.addAttribute(generator.makeSignatureAttribute(signature));

        std::vector<InnerClassEntry> innerClasses;
        const auto addInner = [&](const symbolic::Symbol& inner, uint16_t classFlags)
        {
            const auto& innerType = std::get<semantic::TypeSymbol>(inner.data);
            const auto& outer = requireTypeSymbol(inner.owner);
            const auto suffix = ustr_view(innerType.binaryName).substr(outer.binaryName.size());
            const bool anonymous = suffix.starts_with(generated::ANONYMOUS_CLASS_PREFIX);
            const bool local = suffix.starts_with(generated::LOCAL_CLASS_PREFIX);
            auto innerFlags = makeInnerClassAccessFlags(inner.modifiers);
            constexpr uint16_t innerKindFlags = 0x7610; // Final, interface, abstract, synthetic, annotation, enum.
            innerFlags |= classFlags & innerKindFlags;
            innerClasses.push_back({generator.addClass(internalClassName(innerType)),
                local || anonymous ? uint16_t{0} : generator.addClass(internalClassName(outer)),
                anonymous ? uint16_t{0} : generator.addUtf8(inner.name), innerFlags});
        };
        const auto owner = ast.symbols.find(symbol.owner);
        if (owner != ast.symbols.end() && std::holds_alternative<semantic::TypeSymbol>(owner->second.data))
        {
            addInner(symbol, flags);
            const auto& enclosing = std::get<semantic::TypeSymbol>(owner->second.data);
            const auto suffix = ustr_view(type.binaryName).substr(enclosing.binaryName.size());
            if (suffix.starts_with(generated::LOCAL_CLASS_PREFIX) || suffix.starts_with(generated::ANONYMOUS_CLASS_PREFIX))
            {
                HexGenerator attribute;
                attribute.writeU2(generator.addClass(internalClassName(enclosing)));
                uint16_t enclosingMethod = 0;
                for (auto scope = type.memberScope; scope != semantic::ScopeId::Invalid;)
                {
                    const auto& info = ast.scopes.at(scope);
                    if (info.owner == owner->first)
                        break;
                    const auto entry = ast.symbols.find(info.owner);
                    if (entry != ast.symbols.end())
                    {
                        if (const auto* executable = std::get_if<semantic::ExecutableSymbol>(&entry->second.data))
                        {
                            const auto methodName = executable->kind == semantic::ExecutableKind::Constructor
                                ? INIT_METHOD : ustr_view(entry->second.name);
                            enclosingMethod = generator.addNameAndType(methodName, getDescriptor(*executable));
                            break;
                        }
                    }
                    scope = info.parent;
                }
                attribute.writeU2(enclosingMethod);
                generator.addAttribute(generator.makeAttribute(AttributeType::EnclosingMethod, attribute.bytes()));
            }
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
            {
                processType(*nested, file, directory);
                const auto nestedPath = directory / Path{fs::path(internalClassName(requireTypeSymbol(nested->symbol->id)) + u".class")};
                addInner(*nested->symbol, results.at(nestedPath).getAccessFlags());
            }
        }
        if (!innerClasses.empty())
            generator.addAttribute(generator.makeInnerClassesAttribute(innerClasses));

        const Path outputPath = directory / Path{fs::path(name + u".class")};
        if (!results.try_emplace(outputPath, smove(generator.getClassFile())).second)
        {
            throw std::logic_error("Duplicate class output: " + outputPath.string());
        }
    }

    void BCAssembler::processCompilationUnit(const symbolic::CompilationUnit& compilationUnit, const Path& file,
        const Path& directory)
    {
        if (compilationUnit.moduleDecl)
            processModule(*compilationUnit.moduleDecl, file, directory);
        if (compilationUnit.packageDecl && !compilationUnit.packageDecl->annotations.empty() && compilationUnit.package)
        {
            auto name = compilationUnit.package->qualifiedName;
            std::ranges::replace(name, u'.', u'/');
            if (!name.empty())
                name += u'/';
            name += u"package-info";
            ClassFileGenerator generator(targetLevel);
            generator.defineClass(name, makeClassAccessFlags({}, {ClassAccessFlag::INTERFACE,
                ClassAccessFlag::ABSTRACT, ClassAccessFlag::SYNTHETIC}));
            std::vector<const symbolic::Annotation*> annotations;
            for (const auto& annotation : compilationUnit.packageDecl->annotations)
                annotations.push_back(annotation.get());
            std::vector<AttributeInfo> attributes;
            addAnnotations(annotations, generator, attributes);
            if (debugInfo.contains(DebugInfo::Source))
                attributes.push_back(generator.makeSourceFileAttribute(file.filename().u16string()));
            for (auto& attribute : attributes)
                generator.addAttribute(smove(attribute));
            const auto path = directory / Path{fs::path(name + u".class")};
            if (!results.try_emplace(path, smove(generator.getClassFile())).second)
                throw std::logic_error("Duplicate package output: " + path.string());
        }
        for (const auto& declaration : compilationUnit.decls)
            if (const auto* type = dynamic_cast<const symbolic::TypeDecl*>(declaration.get()))
                processType(*type, file, directory);
    }

    void BCAssembler::processModule(const symbolic::ModuleDecl& declaration, const Path& file, const Path& directory)
    {
        if (targetLevel < LangLevel::Nine)
            throw std::logic_error("Module class files require target Java 9 or later");
        const auto& symbol = *declaration.symbol;
        const auto& module = std::get<semantic::ModuleSymbol>(symbol.data);
        ClassFileGenerator generator(targetLevel);
        generator.defineClass(u"module-info", static_cast<uint16_t>(ClassAccessFlag::MODULE), {});
        if (debugInfo.contains(DebugInfo::Source))
            generator.addAttribute(generator.makeSourceFileAttribute(file.filename().u16string()));
        std::vector<const symbolic::Annotation*> annotations;
        for (const auto& annotation : declaration.annotations)
            annotations.push_back(annotation.get());
        std::vector<AttributeInfo> attributes;
        addAnnotations(annotations, generator, attributes);
        for (auto& item : attributes)
            generator.addAttribute(smove(item));

        HexGenerator attribute;
        const auto moduleIndex = [&](ustr_view name)
        {
            return generator.addConstantObj(makeUniq<ModuleConstantPoolObj>(generator.addUtf8(name)));
        };
        const auto packageIndex = [&](ustr name)
        {
            std::ranges::replace(name, u'.', u'/');
            return generator.addConstantObj(makeUniq<PackageConstantPoolObj>(generator.addUtf8(name)));
        };
        attribute.writeU2(moduleIndex(symbol.name));
        attribute.writeU2(declaration.isOpen ? 0x0020 : 0);
        attribute.writeU2(0); // Module version.
        const bool implicitJavaBase = symbol.name != JAVA_BASE_MODULE
            && std::ranges::none_of(module.requiresModules, [&](const auto& requirement)
                { return requireSymbol(requirement.module).name == JAVA_BASE_MODULE; });
        attribute.writeU2(static_cast<uint16_t>(module.requiresModules.size() + implicitJavaBase));
        if (implicitJavaBase)
        {
            attribute.writeU2(moduleIndex(JAVA_BASE_MODULE));
            attribute.writeU2(0x8000); // ACC_MANDATED.
            attribute.writeU2(0);
        }
        for (const auto& requirement : module.requiresModules)
        {
            attribute.writeU2(moduleIndex(requireSymbol(requirement.module).name));
            attribute.writeU2((requirement.isTransitive ? 0x0020 : 0) | (requirement.isStatic ? 0x0040 : 0));
            attribute.writeU2(0);
        }
        for (const auto kind : {ast::ModuleDirectiveType::Exports, ast::ModuleDirectiveType::Opens})
        {
            const auto count = std::ranges::count_if(declaration.directives, [&](const auto& directive)
                { return directive->directiveType == kind; });
            attribute.writeU2(static_cast<uint16_t>(count));
            for (const auto& directive : declaration.directives)
            {
                if (directive->directiveType != kind)
                    continue;
                attribute.writeU2(packageIndex(directive->name));
                attribute.writeU2(0);
                attribute.writeU2(static_cast<uint16_t>(directive->targetNames.size()));
                for (const auto& target : directive->targetNames)
                    attribute.writeU2(moduleIndex(target));
            }
        }
        attribute.writeU2(static_cast<uint16_t>(module.uses.size()));
        for (const auto service : module.uses)
            attribute.writeU2(generator.addClass(internalClassName(requireTypeSymbol(service))));
        attribute.writeU2(static_cast<uint16_t>(module.provides.size()));
        for (const auto& provider : module.provides)
        {
            attribute.writeU2(generator.addClass(internalClassName(requireTypeSymbol(provider.service))));
            attribute.writeU2(static_cast<uint16_t>(provider.implementations.size()));
            for (const auto implementation : provider.implementations)
                attribute.writeU2(generator.addClass(internalClassName(requireTypeSymbol(implementation))));
        }
        generator.addAttribute(generator.makeAttribute(AttributeType::Module, attribute.bytes()));
        const auto path = directory / Path("module-info.class");
        if (!results.try_emplace(path, smove(generator.getClassFile())).second)
            throw std::logic_error("Duplicate module output: " + path.string());
    }

    std::map<Path, ClassFile> BCAssembler::assemble(
        const std::function<void(const Path&, const std::exception&)>& reportError)
    {
        results.clear();

        std::set<ustr> modules;
        for (const auto& [file, unit] : ast.units)
            if (unit.moduleDecl)
                modules.insert(unit.moduleDecl->symbol->name);
        for (const auto& [file, unit] : ast.units)
        {
            try
            {
                const auto directory = modules.size() > 1 && unit.module
                    ? Path{fs::path(unit.module->name)} : Path{};
                processCompilationUnit(unit, file, directory);
            }
            catch (const std::exception& error)
            {
                if (!reportError)
                {
                    throw;
                }
                reportError(file, error);
            }
        }

        return smove(results);
    }
} // javac
