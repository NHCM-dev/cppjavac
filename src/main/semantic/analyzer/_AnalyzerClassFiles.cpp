//
// Created by NHCM on 2026/12/10.
//

#include "SemanticAnalyzer.h"

#include <algorithm>

#include "main/bytecode/defs/AttributeDef.h"

namespace javac::semantic
{
    TypeId SemanticAnalyzer::resolveDescriptorType(const bc::FieldDescriptor& descriptor, const Path& preferred)
    {
        TypeId type;
        if (const PrimitiveType* primitive = std::get_if<PrimitiveType>(&descriptor.elementType))
        {
            type = typePrimitive(*primitive);
        } else
        {
            const SymbolId declaration = loadExternalType(std::get<ustr_view>(descriptor.elementType),
                                                           SourceUnitId::Invalid, preferred);
            if (declaration == SymbolId::Invalid)
            {
                return TypeId::Invalid;
            }
            type = addType(DeclaredType{
                .declaration = declaration,
                .isRaw = !queryAsTypeSymbol(declaration).typeParameters.empty()
            });
        }

        for (std::size_t i = 0; i < descriptor.dimensions; ++i)
        {
            type = addType(ArrayType{.component = type});
        }
        return type;
    }

    void SemanticAnalyzer::loadExternalMembers(SymbolId owner)
    {
        const ClassFileDeclaration* origin = std::get_if<ClassFileDeclaration>(&querySymbol(owner).origin);
        if (!origin || !loadedExternalMembers.insert(owner).second)
        {
            return;
        }

        TypeSymbol& type = queryAsTypeSymbol(owner);
        ustr internalName = type.binaryName;
        std::ranges::replace(internalName, u'.', u'/');
        const LocatedClassFile* located = classpathReader.readClass(internalName, origin->container);
        if (!located)
        {
            return;
        }

        const bc::ClassFile& file = located->file;
        ScopeRecord& scope = queryScope(type.memberScope);
        const std::unordered_map<ustr, SymbolId> classVariables = signatureVariables(owner);
        for (const bc::FieldInfo& field : file.getFields())
        {
            if (bc::hasFlag(field.accessFlags, bc::FieldAccessFlag::SYNTHETIC))
            {
                continue;
            }

            const opt<ustr_view> name = field.getName(file);
            const opt<ustr_view> descriptor = field.getDescriptor(file);
            if (!name || !descriptor)
            {
                continue;
            }

            const opt<bc::FieldDescriptor> parsed = bc::parseFieldDescriptor(*descriptor);
            TypeId fieldType = parsed ? resolveDescriptorType(*parsed, origin->container) : TypeId::Invalid;
            if (fieldType == TypeId::Invalid)
            {
                continue;
            }
            if (const opt<ustr_view> text = file.getSignature(field.attributes))
            {
                if (const opt<bc::SignatureType> signature = bc::parseFieldSignature(*text))
                {
                    const TypeId generic = resolveSignatureType(*signature, classVariables, origin->container);
                    if (generic != TypeId::Invalid)
                        fieldType = generic;
                }
            }

            const SymbolId id = addSymbol(SymbolRecord{
                .name = ustr(*name),
                .owner = owner,
                .origin = *origin,
                .modifiers = field.getModifiers(),
                .data = VariableSymbol{
                    .kind = bc::hasFlag(field.accessFlags, bc::FieldAccessFlag::ENUM)
                                ? VariableKind::EnumConstant
                                : VariableKind::Field,
                    .type = fieldType,
                    .constantValue = field.getConstantValue(file, *parsed)
                }
            });
            readApiFlags(id, file, field.attributes);
            scope.variables[ustr(*name)].push_back({id});
        }

        for (const bc::MethodInfo& method : file.getMethods())
        {
            if (bc::hasFlag(method.accessFlags, bc::MethodAccessFlag::SYNTHETIC)
                || bc::hasFlag(method.accessFlags, bc::MethodAccessFlag::BRIDGE))
            {
                continue;
            }

            const opt<ustr_view> name = method.getName(file);
            const opt<ustr_view> descriptor = method.getDescriptor(file);
            const bool constructor = name == u"<init>";
            if (!name || (!constructor && name->starts_with(u'<')) || !descriptor)
            {
                continue;
            }

            const opt<bc::MethodDescriptor> parsed = bc::parseMethodDescriptor(*descriptor);
            if (!parsed)
            {
                continue;
            }

            std::vector<TypeId> parameters;
            for (const bc::FieldDescriptor& parameter : parsed->parameters)
            {
                parameters.push_back(resolveDescriptorType(parameter, origin->container));
            }
            TypeId externalEnclosingParameter = TypeId::Invalid;
            if (constructor && !parameters.empty() && requiresEnclosingInstance(owner))
            {
                if (const DeclaredType* enclosing = std::get_if<DeclaredType>(&queryType(parameters.front()));
                    enclosing && enclosing->declaration == querySymbol(owner).owner)
                {
                    // The class-file descriptor contains the enclosing instance as a leading parameter.
                    externalEnclosingParameter = parameters.front();
                    parameters.erase(parameters.begin());
                }
            }

            const TypeId returnType = parsed->returnType
                ? resolveDescriptorType(*parsed->returnType, origin->container) : typeVoid();
            if (returnType == TypeId::Invalid || jcutils::contains(parameters, TypeId::Invalid))
            {
                continue;
            }

            const SymbolId id = addSymbol(SymbolRecord{
                .name = constructor ? querySymbol(owner).name : ustr(*name),
                .owner = owner,
                .origin = *origin,
                .modifiers = method.getModifiers(),
                .data = ExecutableSymbol{
                    .kind = constructor ? ExecutableKind::Constructor
                        : type.kind == TypeDeclarationKind::Annotation ? ExecutableKind::AnnotationElement
                                                                      : ExecutableKind::Method,
                    .returnType = returnType,
                    .externalEnclosingParameter = externalEnclosingParameter,
                    .isVarargs = bc::hasFlag(method.accessFlags, bc::MethodAccessFlag::VARARGS),
                    .hasAnnotationDefault = file.findAttribute<bc::AnnotationDefaultAttr>(method.attributes) != nullptr
                }
            });

            readApiFlags(id, file, method.attributes);
            ExecutableSymbol& executable = queryAsExecutableSymbol(id);
            for (ustr_view name : method.getExceptionNames(file))
            {
                const SymbolId thrown = loadExternalType(name, SourceUnitId::Invalid, origin->container);
                if (thrown != SymbolId::Invalid)
                {
                    executable.thrownTypes.push_back(addType(DeclaredType{.declaration = thrown}));
                }
            }
            if (const opt<ustr_view> text = file.getSignature(method.attributes))
            {
                const opt<bc::GenericSignature> signature = bc::parseMethodSignature(*text);
                if (signature && signature->types.size() == parameters.size())
                {
                    std::unordered_map<ustr, SymbolId> variables = classVariables;
                    std::vector<SymbolId> formals = registerSignatureParameters(signature->parameters, id, variables);
                    for (std::size_t i = 0; i < formals.size(); ++i)
                    {
                        for (const bc::SignatureType& bound : signature->parameters[i].bounds)
                        {
                            const TypeId resolved = resolveSignatureType(bound, variables, origin->container);
                            if (resolved != TypeId::Invalid)
                                queryAsTypeParameterSymbol(formals[i]).upperBounds.push_back(resolved);
                        }
                    }
                    std::vector<TypeId> genericParameters;
                    for (const bc::SignatureType& parameter : signature->types)
                    {
                        genericParameters.push_back(resolveSignatureType(parameter, variables, origin->container));
                    }
                    const TypeId genericReturn = resolveSignatureType(*signature->returnType, variables, origin->container);
                    if (genericReturn != TypeId::Invalid && !jcutils::contains(genericParameters, TypeId::Invalid))
                    {
                        parameters = smove(genericParameters);
                        executable.returnType = genericReturn;
                        executable.typeParameters = smove(formals);
                        if (!signature->thrownTypes.empty())
                            executable.thrownTypes.clear();
                        for (const bc::SignatureType& thrown : signature->thrownTypes)
                        {
                            const TypeId resolved = resolveSignatureType(thrown, variables, origin->container);
                            if (resolved != TypeId::Invalid)
                                executable.thrownTypes.push_back(resolved);
                        }
                    }
                }
            }
            for (TypeId parameter : parameters)
            {
                const SymbolId parameterId = addSymbol(SymbolRecord{
                    .owner = id,
                    .origin = *origin,
                    .data = VariableSymbol{.kind = VariableKind::Parameter, .type = parameter}
                });
                executable.parameters.push_back(parameterId);
            }
            if (constructor)
            {
                type.constructors.push_back(id);
            } else
            {
                scope.methods[ustr(*name)].push_back({id});
            }
        }
    }

    SymbolId SemanticAnalyzer::loadExternalType(ustr_view internalName, SourceUnitId unit, const Path& preferred)
    {
        ustr binaryName(internalName);
        std::ranges::replace(binaryName, u'/', u'.');
        const auto [first, last] = sourceTypesByBinaryName.equal_range(binaryName);
        for (auto source = first; source != last; ++source)
        {
            if (!moduleAccessError(declaringPackage(source->second), unit))
            {
                return source->second;
            }
        }
        SymbolId context = SymbolId::Invalid;
        if (unit != SourceUnitId::Invalid)
        {
            context = querySourceUnit(unit).module;
        }
        else if (const auto provider = moduleArchives.find(preferred); provider != moduleArchives.end())
        {
            context = provider->second;
        }
        const Path archive = moduleArchiveFor(internalName, context);
        const LocatedClassFile* located = classpathReader.readClass(internalName, archive);
        if (!located || located->file.isModule())
        {
            return first == last ? SymbolId::Invalid : first->second;
        }
        const auto key = std::pair{located->container, ustr(internalName)};
        if (const auto cached = externalTypes.find(key); cached != externalTypes.end())
        {
            return cached->second;
        }
        const bc::ClassFile& classFile = located->file;

        TypeSymbol type;
        type.binaryName = binaryName;
        type.canonicalName = binaryName;
        if (classFile.isAnnotation())
        {
            type.kind = TypeDeclarationKind::Annotation;
        } else if (classFile.isInterface())
        {
            type.kind = TypeDeclarationKind::Interface;
        } else if (classFile.isEnum())
        {
            type.kind = TypeDeclarationKind::Enum;
        } else if (classFile.isRecord())
        {
            type.kind = TypeDeclarationKind::Record;
        }

        ustr simpleName(*classFile.getSimpleClassName());
        ScopeId parentScope = ScopeId::Invalid;
        SymbolId owner = SymbolId::Invalid;
        uint16_t accessFlags = classFile.getAccessFlags();

        if (const auto inner = classFile.getInnerClassInfo())
        {
            if (!inner->outerName || !inner->simpleName
                || !internalName.starts_with(ustr(*inner->outerName) + u'$'))
            {
                return SymbolId::Invalid;
            }

            owner = loadExternalType(*inner->outerName, unit, located->container);
            if (owner == SymbolId::Invalid)
            {
                return SymbolId::Invalid;
            }

            // The outer class can refer to this member while loading its own supertypes.
            if (const auto member = externalTypes.find(key); member != externalTypes.end())
            {
                return member->second;
            }

            const auto& outer = queryAsTypeSymbol(owner);
            parentScope = outer.memberScope;
            simpleName = *inner->simpleName;
            type.canonicalName = outer.canonicalName + u'.' + simpleName;
            accessFlags = inner->accessFlags;
        }

        if (owner == SymbolId::Invalid)
        {
            ustr packageName(*classFile.getPackageName());
            std::ranges::replace(packageName, u'/', u'.');
            SymbolId module = SymbolId::Invalid;
            if (const auto origin = moduleArchives.find(located->container); origin != moduleArchives.end())
            {
                module = origin->second;
            }
            owner = getOrAddPackage(packageName, {}, module);
            parentScope = queryAsPackageSymbol(owner).memberScope;
        }

        const ScopeId memberScope = addScope(ScopeRecord{.kind = ScopeKind::Type, .parent = parentScope});
        type.memberScope = memberScope;
        ClassFileDeclaration origin{
            .file = located->path,
            .container = located->container,
            .archiveEntry = located->archiveEntry,
            .permittedBinaryNames = classFile.getPermittedSubclassBinaryNames()
        };

        SymbolRecord symbol{
            .name = simpleName,
            .owner = owner,
            .origin = smove(origin),
            .data = smove(type)
        };
        if (bc::hasFlag(accessFlags, bc::ClassAccessFlag::PUBLIC))
        {
            symbol.modifiers.push_back(FlagType::Public);
        }
        if (bc::hasFlag(accessFlags, bc::InnerClassAccessFlag::PRIVATE))
        {
            symbol.modifiers.push_back(FlagType::Private);
        }
        if (bc::hasFlag(accessFlags, bc::InnerClassAccessFlag::PROTECTED))
        {
            symbol.modifiers.push_back(FlagType::Protected);
        }
        if (bc::hasFlag(accessFlags, bc::InnerClassAccessFlag::STATIC))
        {
            symbol.modifiers.push_back(FlagType::Static);
        }
        if (bc::hasFlag(accessFlags, bc::ClassAccessFlag::FINAL))
        {
            symbol.modifiers.push_back(FlagType::Final);
        }
        if (bc::hasFlag(accessFlags, bc::ClassAccessFlag::ABSTRACT))
        {
            symbol.modifiers.push_back(FlagType::Abstract);
        }

        const SymbolId id = addSymbol(smove(symbol));
        readApiFlags(id, classFile, classFile.getClassAttributes());
        queryScope(memberScope).owner = id;
        queryScope(parentScope).types[simpleName].push_back({id});
        auto& registered = queryAsTypeSymbol(id);
        result.classes.try_emplace(registered.canonicalName, id);
        externalTypes.emplace(key, id);

        auto& fileOrigin = std::get<ClassFileDeclaration>(querySymbol(id).origin);
        const auto loadSupertype = [&](opt<ustr_view> name)
        {
            if (!name)
            {
                return TypeId::Invalid;
            }

            const SymbolId declaration = loadExternalType(*name, SourceUnitId::Invalid, located->container);
            if (declaration == SymbolId::Invalid)
            {
                fileOrigin.missingSupertypeNames.emplace_back(*name);
                return TypeId::Invalid;
            }
            return addType(DeclaredType{.declaration = declaration});
        };

        if (!classFile.isInterface())
        {
            registered.superclass = loadSupertype(classFile.getSuperClassName());
        }
        for (std::size_t i = 0; i < classFile.getInterfaceCount(); ++i)
        {
            const TypeId interfaceType = loadSupertype(classFile.interfaceNameAt(i));
            if (interfaceType != TypeId::Invalid)
            {
                registered.interfaces.push_back(interfaceType);
            }
        }
        readClassSignature(id, classFile);
        return id;
    }
}
