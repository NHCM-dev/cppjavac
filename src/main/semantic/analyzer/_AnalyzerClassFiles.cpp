//
// Created by NHCM on 2026/12/10.
//

#include "SemanticAnalyzer.h"

#include <algorithm>

namespace javac::semantic
{
    TypeId SemanticAnalyzer::resolveDescriptorType(const bc::FieldDescriptor& descriptor)
    {
        TypeId type;
        if (const PrimitiveType* primitive = std::get_if<PrimitiveType>(&descriptor.elementType))
        {
            type = typePrimitive(*primitive);
        } else
        {
            const SymbolId declaration = loadExternalType(std::get<ustr_view>(descriptor.elementType));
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

        const TypeSymbol& type = queryAsTypeSymbol(owner);
        ustr internalName = type.binaryName;
        std::ranges::replace(internalName, u'.', u'/');
        const LocatedClassFile* located = readClassFile(internalName);
        if (!located)
        {
            return;
        }

        const bc::ClassFile& file = located->file;
        ScopeRecord& scope = queryScope(type.memberScope);
        for (const bc::FieldInfo& field : file.fields)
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
            const TypeId fieldType = parsed ? resolveDescriptorType(*parsed) : TypeId::Invalid;
            if (fieldType == TypeId::Invalid)
            {
                continue;
            }

            const SymbolId id = addSymbol(SymbolRecord{
                .name = ustr(*name),
                .owner = owner,
                .origin = *origin,
                .modifiers = field.getModifiers(),
                .data = VariableSymbol{
                    .kind = VariableKind::Field,
                    .type = fieldType,
                    .constantValue = field.getConstantValue(file, *parsed)
                }
            });
            scope.variables[ustr(*name)].push_back({id});
        }

        for (const bc::MethodInfo& method : file.methods)
        {
            if (bc::hasFlag(method.accessFlags, bc::MethodAccessFlag::SYNTHETIC)
                || bc::hasFlag(method.accessFlags, bc::MethodAccessFlag::BRIDGE))
            {
                continue;
            }

            const opt<ustr_view> name = method.getName(file);
            const opt<ustr_view> descriptor = method.getDescriptor(file);
            if (!name || name->starts_with(u'<') || !descriptor)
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
                parameters.push_back(resolveDescriptorType(parameter));
            }

            const TypeId returnType = parsed->returnType ? resolveDescriptorType(*parsed->returnType) : typeVoid();
            if (returnType == TypeId::Invalid || jcutils::contains(parameters, TypeId::Invalid))
            {
                continue;
            }

            const SymbolId id = addSymbol(SymbolRecord{
                .name = ustr(*name),
                .owner = owner,
                .origin = *origin,
                .modifiers = method.getModifiers(),
                .data = ExecutableSymbol{
                    .kind = ExecutableKind::Method,
                    .returnType = returnType,
                    .isVarargs = bc::hasFlag(method.accessFlags, bc::MethodAccessFlag::VARARGS)
                }
            });

            ExecutableSymbol& executable = queryAsExecutableSymbol(id);
            for (TypeId parameter : parameters)
            {
                const SymbolId parameterId = addSymbol(SymbolRecord{
                    .owner = id,
                    .origin = *origin,
                    .data = VariableSymbol{.kind = VariableKind::Parameter, .type = parameter}
                });
                executable.parameters.push_back(parameterId);
            }
            scope.methods[ustr(*name)].push_back({id});
        }
    }

    SymbolId SemanticAnalyzer::loadExternalType(ustr_view internalName)
    {
        const SymbolId cached = findExternalType(internalName);
        if (cached != SymbolId::Invalid)
        {
            return cached;
        }

        ustr binaryName(internalName);
        std::ranges::replace(binaryName, u'/', u'.');
        if (const auto source = sourceTypesByBinaryName.find(binaryName); source != sourceTypesByBinaryName.end())
        {
            return source->second;
        }

        const LocatedClassFile* located = readClassFile(internalName);
        if (!located || located->file.isModule())
        {
            return SymbolId::Invalid;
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
        uint16_t accessFlags = classFile.accessFlags;

        if (const auto inner = classFile.getInnerClassInfo())
        {
            if (!inner->outerName || !inner->simpleName
                || !internalName.starts_with(ustr(*inner->outerName) + u'$'))
            {
                return SymbolId::Invalid;
            }

            owner = loadExternalType(*inner->outerName);
            if (owner == SymbolId::Invalid)
            {
                return SymbolId::Invalid;
            }

            // The outer class can refer to this member while loading its own supertypes.
            if (const SymbolId member = findExternalType(internalName); member != SymbolId::Invalid)
            {
                return member;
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
            owner = getOrAddPackage(packageName);
            parentScope = queryAsPackageSymbol(owner).memberScope;
        }

        if (const SymbolId existing = findTypeByCanonicalName(type.canonicalName); existing != SymbolId::Invalid)
        {
            return queryAsTypeSymbol(existing).binaryName == binaryName ? existing : SymbolId::Invalid;
        }

        const ScopeId memberScope = addScope(ScopeRecord{.kind = ScopeKind::Type, .parent = parentScope});
        type.memberScope = memberScope;
        ClassFileDeclaration origin{
            .file = located->path,
            .permittedBinaryNames = classFile.getPermittedSubclassBinaryNames()
        };
        if (origin.file.extension() == ".jar")
        {
            const auto entry = fs::path(ustr(internalName) + u".class").generic_u8string();
            origin.archiveEntry = std::string(entry.begin(), entry.end());
        }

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
        queryScope(memberScope).owner = id;
        queryScope(parentScope).types[simpleName].push_back({id});
        auto& registered = queryAsTypeSymbol(id);
        result.classes.try_emplace(registered.canonicalName, id);
        addExternalType(internalName, id);

        auto& fileOrigin = std::get<ClassFileDeclaration>(querySymbol(id).origin);
        const auto loadSupertype = [&](opt<ustr_view> name)
        {
            if (!name)
            {
                return TypeId::Invalid;
            }

            const SymbolId declaration = loadExternalType(*name);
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
        for (std::size_t i = 0; i < classFile.interfaces.size(); ++i)
        {
            const TypeId interfaceType = loadSupertype(classFile.interfaceNameAt(i));
            if (interfaceType != TypeId::Invalid)
            {
                registered.interfaces.push_back(interfaceType);
            }
        }
        return id;
    }
}
