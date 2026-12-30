//
// Created by NHCM on 2026/12/12.
//

#include "SemanticAnalyzer.h"
#include "main/core/def/GeneratedNames.h"
#include "main/tool/EncodingTool.h"
#include "main/util/DataUtil.h"

namespace javac::semantic
{
    void SemanticAnalyzer::registerTopLevelType(const ast::TypeDecl* typeDecl, SourceUnitId unitId,
        SymbolId owner, ScopeId parentScope)
    {
        TypeSymbol type;

        PackageSymbol& package = queryAsPackageSymbol(owner);
        if (package.qualifiedName.empty())
        {
            type.canonicalName = typeDecl->name;
        } else
        {
            type.canonicalName = package.qualifiedName + u"." + typeDecl->name;
        }
        type.binaryName = type.canonicalName;

        ScopeNames& names = packageScope(owner).types;
        const SymbolId typeSymbolId = addTypeDeclaration(names, *typeDecl, unitId, owner, parentScope, smove(type));

        registerMemberTypes(typeDecl->members, unitId, typeSymbolId);
    }

    void SemanticAnalyzer::registerMemberType(const ast::TypeDecl* typeDecl, SourceUnitId unitId, SymbolId owner)
    {
        TypeSymbol type;

        TypeSymbol& ownerType = queryAsTypeSymbol(owner);
        type.canonicalName = ownerType.canonicalName + u'.' + typeDecl->name;
        type.binaryName = ownerType.binaryName + u'$' + typeDecl->name;

        ScopeNames& names = queryScope(ownerType.memberScope).types;
        const SymbolId typeSymbolId = addTypeDeclaration(names, *typeDecl, unitId, owner, ownerType.memberScope,
                                                         smove(type));

        if (ownerType.kind == TypeDeclarationKind::Interface || ownerType.kind == TypeDeclarationKind::Annotation)
        {
            auto& modifiers = querySymbol(typeSymbolId).modifiers;
            for (const auto flag : {FlagType::Public, FlagType::Static})
                if (!jcutils::contains(modifiers, flag))
                    modifiers.push_back(flag);
        }
        registerMemberTypes(typeDecl->members, unitId, typeSymbolId);
    }

    void SemanticAnalyzer::registerMemberTypes(std::span<const uptr<ast::Decl>> members, SourceUnitId unit,
        SymbolId owner)
    {
        for (const auto& member : members)
        {
            if (const auto* nested = dynamic_cast<const ast::TypeDecl*>(member.get()))
                registerMemberType(nested, unit, owner);
            else if (const auto* alias = dynamic_cast<const ast::TypeAliasDecl*>(member.get()))
                registerTypeAlias(*alias, unit, queryAsTypeSymbol(owner).memberScope);
        }
    }

    void SemanticAnalyzer::registerTypeAlias(const ast::TypeAliasDecl& declaration, SourceUnitId unit, ScopeId scope)
    {
        auto& record = queryScope(scope);
        addDeclaration(record.types, declaration, SymbolRecord{
            .name = declaration.name, .owner = record.owner,
            .origin = SourceDeclaration{.unit = unit, .node = &declaration},
            .data = TypeAliasSymbol{.scope = scope}
        });
        checkDuplicateDeclaration(record.types.at(declaration.name), unit, declaration.range);
    }

    SymbolId SemanticAnalyzer::enclosingType(ScopeId scope)
    {
        for (; scope != ScopeId::Invalid; scope = queryScope(scope).parent)
        {
            const ScopeRecord& record = queryScope(scope);
            if (record.kind == ScopeKind::Type)
            {
                return record.owner;
            }
        }
        return SymbolId::Invalid;
    }

    void SemanticAnalyzer::registerLocalType(const ast::TypeDecl& declaration, SourceUnitId unitId, ScopeId scope)
    {
        if (result.declarations.contains(&declaration))
        {
            return;
        }
        const SymbolId owner = enclosingType(scope);
        const ustr index = EncodingTool::utf8ToUtf16(std::to_string(symbolIdCounter));
        const ustr binaryName = queryAsTypeSymbol(owner).binaryName + generated::LOCAL_CLASS_PREFIX + index + u'-' + declaration.name;
        const SymbolId id = addTypeDeclaration(queryScope(scope).types, declaration, unitId, owner, scope,
            TypeSymbol{.canonicalName = binaryName, .binaryName = binaryName});
        registerMemberTypes(declaration.members, unitId, id);

        resolveTypeHeader(declaration, unitId);
        std::unordered_map<SymbolId, DfsState> visits;
        dfsCyclicInheritance(id, visits, unitId, declaration.range);
        readTypeFields(declaration, declaration.members, id, unitId);
        readTypeMethods(declaration.members, id, unitId);
        analyzeTypeBodies(declaration, unitId);
    }

    TypeId SemanticAnalyzer::analyzeAnonymousClass(const ast::NewExpr& expression, TypeId base,
                                                  SourceUnitId unitId, ScopeId scope)
    {
        if (const auto existing = result.declarations.find(&expression); existing != result.declarations.end())
        {
            if (const auto errors = anonymousClassErrors.find(&expression); errors != anonymousClassErrors.end())
            {
                result.errors.insert(result.errors.end(), errors->second.begin(), errors->second.end());
            }
            return addType(DeclaredType{.declaration = existing->second});
        }

        const auto errorsBefore = result.errors.size();
        const auto id = analyzeAnonymousBody(expression, *expression.members, base, unitId, scope);
        if (result.errors.size() != errorsBefore)
        {
            anonymousClassErrors.emplace(&expression,
                std::vector<SemanticError>(result.errors.begin() + errorsBefore, result.errors.end()));
        }
        return addType(DeclaredType{.declaration = id});
    }

    SymbolId SemanticAnalyzer::analyzeAnonymousBody(const ast::ASTNode& node,
        std::span<const uptr<ast::Decl>> members, TypeId base, SourceUnitId unitId, ScopeId scope)
    {
        const SymbolId owner = enclosingType(scope);
        const SymbolId baseId = std::get<DeclaredType>(queryType(base)).declaration;
        const ustr index = EncodingTool::utf8ToUtf16(std::to_string(symbolIdCounter));
        const ustr binaryName = queryAsTypeSymbol(owner).binaryName + generated::ANONYMOUS_CLASS_PREFIX + index;
        const ScopeId classScope = addScope(ScopeRecord{.kind = ScopeKind::Type, .parent = scope});
        TypeSymbol type{.canonicalName = binaryName, .binaryName = binaryName, .memberScope = classScope};
        if (queryAsTypeSymbol(baseId).kind == TypeDeclarationKind::Interface)
        {
            const SymbolId object = resolveTypeSymbol(JAVA_LANG_OBJECT, unitId);
            if (object != SymbolId::Invalid)
            {
                type.superclass = addType(DeclaredType{.declaration = object});
            }
            type.interfaces.push_back(base);
        }
        else
        {
            type.superclass = base;
        }

        const SymbolId id = addSymbol(SymbolRecord{
            .name = binaryName, .owner = owner,
            .origin = SourceDeclaration{.unit = unitId, .node = &node},
            .data = smove(type)
        });
        queryScope(classScope).owner = id;
        if (dynamic_cast<const ast::NewExpr*>(&node))
            result.declarations.emplace(&node, id);
        result.introducedScopes.emplace(&node, classScope);

        registerMemberTypes(members, unitId, id);
        for (const uptr<ast::Decl>& member : members)
        {
            if (const ast::TypeDecl* nested = dynamic_cast<const ast::TypeDecl*>(member.get()))
            {
                resolveTypeHeader(*nested, unitId);
            }
        }
        readTypeFields(node, members, id, unitId);
        readTypeMethods(members, id, unitId);
        analyzeMemberBodies(node, members, id, unitId, false);
        return id;
    }

    void SemanticAnalyzer::registerField(const ast::FieldDecl* fieldDecl, SourceUnitId unitId, SymbolId owner)
    {
        const TypeSymbol& type = queryAsTypeSymbol(owner);
        const ScopeId scopeId = type.memberScope;
        const TypeId baseType = resolveType(fieldDecl->type, unitId, scopeId);
        ScopeNames& names = queryScope(scopeId).variables;

        std::vector<FlagType> modifiers;
        for (const auto& modifier : fieldDecl->modifiers)
        {
            if (modifier.flagType)
            {
                modifiers.push_back(*modifier.flagType);
            }
        }

        if (type.kind == TypeDeclarationKind::Interface || type.kind == TypeDeclarationKind::Annotation)
        {
            for (const auto flag : {FlagType::Public, FlagType::Static, FlagType::Final})
            {
                if (!jcutils::contains(modifiers, flag))
                {
                    modifiers.push_back(flag);
                }
            }
        }

        for (const auto& declarator : fieldDecl->declarators)
        {
            TypeId fieldType = baseType;
            if (fieldType != TypeId::Invalid)
            {
                for (std::size_t i = 0; i < declarator.dimensions.size(); ++i)
                {
                    fieldType = addType(ArrayType{.component = fieldType});
                }
            }

            addDeclaration(names, declarator, SymbolRecord{
                               .name = declarator.name,
                               .owner = owner,
                               .origin = SourceDeclaration{.unit = unitId, .node = &declarator},
                               .modifiers = modifiers,
                               .data = VariableSymbol{.kind = VariableKind::Field, .type = fieldType}
                           });
            checkDuplicateDeclaration(names.at(declarator.name), unitId, declarator.range);
        }
    }

    SymbolId SemanticAnalyzer::addExecutable(const ast::Decl& declaration, SourceUnitId unitId,
                                             SymbolId owner, const ustr& name, ExecutableKind kind,
                                             std::span<const ast::ModifierFlag> writtenModifiers, ScopeId localScope)
    {
        const TypeSymbol& type = queryAsTypeSymbol(owner);
        SymbolRecord symbol{
            .name = name,
            .owner = owner,
            .origin = SourceDeclaration{.unit = unitId, .node = &declaration},
            .data = ExecutableSymbol{.kind = kind}
        };
        for (const auto& modifier : writtenModifiers)
        {
            if (modifier.flagType)
            {
                symbol.modifiers.push_back(*modifier.flagType);
            }
        }

        auto& modifiers = symbol.modifiers;
        if (kind == ExecutableKind::Constructor && type.kind == TypeDeclarationKind::Enum
            && !jcutils::contains(modifiers, FlagType::Private))
        {
            modifiers.push_back(FlagType::Private);
        }
        if (localScope != ScopeId::Invalid)
        {
            for (ScopeId current = localScope; queryScope(current).kind != ScopeKind::Type;
                 current = queryScope(current).parent)
            {
                if (isStaticContext(queryScope(current)))
                {
                    if (!jcutils::contains(modifiers, FlagType::Static))
                        modifiers.push_back(FlagType::Static);
                    break;
                }
            }
        }
        else if (type.kind == TypeDeclarationKind::Interface || type.kind == TypeDeclarationKind::Annotation)
        {
            const bool isPrivate = jcutils::contains(modifiers, FlagType::Private);
            if (!isPrivate && !jcutils::contains(modifiers, FlagType::Public))
            {
                modifiers.push_back(FlagType::Public);
            }
            if (!isPrivate && !jcutils::contains(modifiers, FlagType::Static)
                && !jcutils::contains(modifiers, FlagType::Default)
                && !jcutils::contains(modifiers, FlagType::Abstract))
            {
                modifiers.push_back(FlagType::Abstract);
            }
        }

        const ScopeId parent = localScope == ScopeId::Invalid ? type.memberScope : localScope;
        SymbolId id;
        if (kind == ExecutableKind::Constructor)
        {
            id = addSymbol(smove(symbol));
            declarations().emplace(&declaration, id);
            queryAsTypeSymbol(owner).constructors.push_back(id);
        } else
        {
            id = addDeclaration(queryScope(parent).methods, declaration, smove(symbol));
        }

        const ScopeId scope = addScope(ScopeRecord{
            .kind = ScopeKind::Executable,
            .parent = parent,
            .owner = id
        });
        result.introducedScopes.emplace(&declaration, scope);
        return id;
    }

    void SemanticAnalyzer::resolveExecutableParameters(SymbolId id,
        std::span<const ast::GenericParameter> typeParameters,
        std::span<const uptr<ast::ParameterDecl>> parameters,
        const opt<ast::ReceiverParameter>& receiver,
        std::span<const ast::TypeNode> thrownTypes)
    {
        const SourceDeclaration& origin = std::get<SourceDeclaration>(querySymbol(id).origin);
        const ScopeId scopeId = result.introducedScopes.at(origin.node);
        ScopeRecord& scope = queryScope(scopeId);
        ExecutableSymbol& executable = queryAsExecutableSymbol(id);

        for (const auto& parameter : typeParameters)
        {
            const SymbolId parameterId = addDeclaration(scope.types, parameter, SymbolRecord{
                                                            .name = parameter.name,
                                                            .owner = id,
                                                            .origin = SourceDeclaration{
                                                                .unit = origin.unit,
                                                                .node = &parameter
                                                            },
                                                            .data = TypeParameterSymbol{}
                                                        });
            executable.typeParameters.push_back(parameterId);
            checkDuplicateDeclaration(scope.types.at(parameter.name), origin.unit, parameter.range);
        }

        for (const auto& parameter : typeParameters)
        {
            if (!parameter.annotations.empty())
                typeAnnotationSites.push_back({parameter.annotations, origin.unit, scopeId, true});
            auto& variable = queryAsTypeParameterSymbol(declarations().at(&parameter));
            for (const auto& bound : parameter.bounds)
            {
                const TypeId boundType = resolveType(bound, origin.unit, scopeId);
                if (boundType != TypeId::Invalid)
                {
                    variable.upperBounds.push_back(boundType);
                }
            }
        }

        if (receiver)
        {
            executable.receiverType = resolveType(receiver->type, origin.unit, scopeId);
        }
        executable.isVarargs = !parameters.empty() && parameters.back()->varargs.has_value();
        for (const auto& parameter : parameters)
        {
            TypeId parameterType = parameter->type
                                       ? resolveType(*parameter->type, origin.unit, scopeId)
                                       : TypeId::Invalid;
            const auto dimensions = parameter->dimensions.size() + parameter->varargs.has_value();
            for (std::size_t i = 0; parameterType != TypeId::Invalid && i < dimensions; ++i)
            {
                parameterType = addType(ArrayType{.component = parameterType});
            }

            SymbolRecord symbol{
                .name = parameter->name,
                .owner = id,
                .origin = SourceDeclaration{.unit = origin.unit, .node = parameter.get()},
                .data = VariableSymbol{.kind = VariableKind::Parameter, .type = parameterType}
            };
            for (const auto& modifier : parameter->modifiers)
            {
                if (modifier.flagType)
                {
                    symbol.modifiers.push_back(*modifier.flagType);
                }
            }
            executable.parameters.push_back(addDeclaration(scope.variables, *parameter, smove(symbol)));
            checkDuplicateDeclaration(scope.variables.at(parameter->name), origin.unit, parameter->range);
        }

        for (const auto& thrown : thrownTypes)
        {
            const TypeId type = resolveType(thrown, origin.unit, scopeId);
            if (type != TypeId::Invalid)
            {
                const SymbolId throwable = resolveTypeSymbol(JAVA_LANG_THROWABLE, origin.unit);
                if (throwable != SymbolId::Invalid
                    && !canInvokeWith(type, addType(DeclaredType{.declaration = throwable}), false))
                    noticeError(SemanticErrorKind::InvalidThrownType, origin.unit, thrown.range, {}, {type});
                else
                    executable.thrownTypes.push_back(type);
            }
        }
    }

    opt<ustr> SemanticAnalyzer::erasedParameterType(TypeId id)
    {
        ustr arrayPrefix;
        std::unordered_set<SymbolId> visited;
        while (id != TypeId::Invalid)
        {
            const TypeRecord& type = queryType(id);
            if (const auto* array = std::get_if<ArrayType>(&type))
            {
                arrayPrefix += u'[';
                id = array->component;
            } else if (const auto* declared = std::get_if<DeclaredType>(&type))
            {
                return arrayPrefix + u'L' + queryAsTypeSymbol(declared->declaration).binaryName + u';';
            } else if (const auto* primitive = std::get_if<PrimitiveType>(&type))
            {
                return arrayPrefix + bc::primitiveDescriptorCode(*primitive);
            } else if (const auto* variable = std::get_if<TypeVariable>(&type))
            {
                if (!visited.insert(variable->declaration).second)
                {
                    return std::nullopt;
                }
                const auto& bounds = queryAsTypeParameterSymbol(variable->declaration).upperBounds;
                if (bounds.empty())
                {
                    return arrayPrefix + u'L' + ustr(JAVA_LANG_OBJECT) + u';';
                }
                id = bounds.front();
            } else
            {
                return std::nullopt;
            }
        }
        return std::nullopt;
    }

    void SemanticAnalyzer::checkDuplicateExecutable(SymbolId id, std::span<const SymbolId> candidates)
    {
        const auto parameterTypes = [&](SymbolId executable) -> opt<std::vector<ustr>>
        {
            std::vector<ustr> signature;
            for (const auto parameter : queryAsExecutableSymbol(executable).parameters)
            {
                auto type = erasedParameterType(queryAsVariableSymbol(parameter).type);
                if (!type)
                {
                    return std::nullopt;
                }
                signature.push_back(smove(*type));
            }
            return signature;
        };

        const auto signature = parameterTypes(id);
        if (!signature)
        {
            return;
        }

        std::vector<SymbolId> duplicates;
        for (const auto candidate : candidates)
        {
            if (candidate != id && parameterTypes(candidate) == signature)
            {
                duplicates.push_back(candidate);
            }
        }
        if (!duplicates.empty())
        {
            duplicates.push_back(id);
            const auto& origin = std::get<SourceDeclaration>(querySymbol(id).origin);
            noticeError(SemanticErrorKind::DuplicateDeclaration, origin.unit, origin.node->range, duplicates);
        }
    }

    void SemanticAnalyzer::registerMethod(const ast::MethodDecl* methodDecl, SourceUnitId unitId, SymbolId owner,
        ScopeId localScope)
    {
        const TypeSymbol& type = queryAsTypeSymbol(owner);

        ExecutableKind kind;
        if (localScope == ScopeId::Invalid && type.kind == TypeDeclarationKind::Annotation)
        {
            kind = ExecutableKind::AnnotationElement;
        } else
        {
            kind = ExecutableKind::Method;
        }

        const SymbolId symbolId = addExecutable(*methodDecl, unitId, owner, methodDecl->name, kind,
            methodDecl->modifiers, localScope);
        if (localScope != ScopeId::Invalid)
            result.localFunctionCaptures.try_emplace(symbolId);
        resolveExecutableParameters(symbolId, methodDecl->typeParameters, methodDecl->parameters,
                                    methodDecl->receiverParam, methodDecl->thrownTypes);

        const ScopeId scope = result.introducedScopes.at(methodDecl);
        TypeId returnType = resolveType(methodDecl->returnType, unitId, scope);
        for (std::size_t i = 0; returnType != TypeId::Invalid && i < methodDecl->returnDimensions.size(); ++i)
        {
            returnType = addType(ArrayType{.component = returnType});
        }
        queryAsExecutableSymbol(symbolId).returnType = returnType;
        queryAsExecutableSymbol(symbolId).hasAnnotationDefault = methodDecl->defaultValue != nullptr;

        const auto parent = queryScope(scope).parent;
        const std::vector<ScopeEntry>& entries = queryScope(parent).methods.at(methodDecl->name);
        std::vector<SymbolId> candidates;
        for (const auto& entry : entries)
        {
            candidates.push_back(entry.symbol);
        }
        checkDuplicateExecutable(symbolId, candidates);

        std::size_t defaults = 0;
        bool valid = true;
        for (const auto& parameter : methodDecl->parameters)
        {
            if (parameter->defaultValue)
                ++defaults;
            else if (defaults)
            {
                noticeError(SemanticErrorKind::InvalidDefaultParameter, unitId, parameter->range,
                    {}, {}, std::nullopt, u"only trailing parameters may have defaults");
                valid = false;
            }
        }
        if (defaults && (kind != ExecutableKind::Method || queryAsExecutableSymbol(symbolId).isVarargs))
        {
            noticeError(SemanticErrorKind::InvalidDefaultParameter, unitId, methodDecl->range,
                {}, {}, std::nullopt, u"defaults require a non-varargs method");
            valid = false;
        }
        if (defaults && valid)
        {
            parameterDefaults.emplace(symbolId, defaults);
            methodsWithDefaults.push_back(symbolId);
        }
    }

    void SemanticAnalyzer::analyzeDefaultParameters()
    {
        // Default bodies can declare anonymous classes that themselves declare defaults.
        for (std::size_t index = 0; index < methodsWithDefaults.size(); ++index)
        {
            const auto id = methodsWithDefaults[index];
            const auto origin = std::get<SourceDeclaration>(querySymbol(id).origin);
            const auto& method = dynamic_cast<const ast::MethodDecl&>(*origin.node);
            const auto parameters = queryAsExecutableSymbol(id).parameters;
            const auto first = parameters.size() - parameterDefaults.at(id);
            auto scopeRecord = queryScope(result.introducedScopes.at(&method));
            for (std::size_t i = first; i < parameters.size(); ++i)
                scopeRecord.variables.erase(method.parameters[i]->name);
            auto scope = std::move(scopeRecord);
            for (std::size_t i = first; i < parameters.size(); ++i)
            {
                // Each default gets a snapshot containing only preceding parameters.
                const auto evaluationScope = addScope(scope);
                analyzeInitializer(method.parameters[i]->defaultValue.get(), queryAsVariableSymbol(parameters[i]).type,
                    origin.unit, evaluationScope);
                scope.variables[method.parameters[i]->name].push_back({parameters[i]});
            }
        }
    }

    void SemanticAnalyzer::registerMethod(const ast::ConstructorDecl* constructorDecl,
        SourceUnitId unitId, SymbolId owner)
    {
        const SymbolId id = addExecutable(*constructorDecl, unitId, owner, constructorDecl->name,
                                          ExecutableKind::Constructor, constructorDecl->modifiers);
        resolveExecutableParameters(id, constructorDecl->typeParameters, constructorDecl->parameters,
                                    constructorDecl->receiverParam, constructorDecl->thrownTypes);
        for (const auto& parameter : constructorDecl->parameters)
        {
            if (parameter->defaultValue)
            {
                noticeError(SemanticErrorKind::InvalidDefaultParameter, unitId, parameter->range,
                    {}, {}, std::nullopt, u"constructors do not support defaults");
            }
        }

        if (constructorDecl->isCompact)
        {
            const SourceDeclaration& origin = std::get<SourceDeclaration>(querySymbol(owner).origin);
            const auto& record = dynamic_cast<const ast::RecordDecl&>(*origin.node);
            ScopeId scope = result.introducedScopes.at(constructorDecl);
            auto& executable = queryAsExecutableSymbol(id);
            for (const auto& component : record.components)
            {
                TypeId componentType = resolveType(component.type, unitId, scope);
                if (component.varargs && componentType != TypeId::Invalid)
                {
                    componentType = addType(ArrayType{.component = componentType});
                }
                const SymbolId parameterId = addSymbol(SymbolRecord{
                    .name = component.name,
                    .owner = id,
                    .origin = SourceDeclaration{.unit = unitId, .node = &component},
                    .data = VariableSymbol{.kind = VariableKind::Parameter, .type = componentType}
                });
                queryScope(scope).variables[component.name].push_back({parameterId});
                executable.parameters.push_back(parameterId);
            }
            executable.isVarargs = !record.components.empty() && record.components.back().varargs.has_value();
        }
        checkDuplicateExecutable(id, queryAsTypeSymbol(owner).constructors);
    }

    void SemanticAnalyzer::registerMethod(const ast::InitializerDecl* initializerDecl, SourceUnitId, SymbolId owner)
    {
        const ScopeId scope = addScope(ScopeRecord{
            .kind = ScopeKind::Initializer,
            .parent = queryAsTypeSymbol(owner).memberScope,
            .owner = owner,
            .staticContext = initializerDecl->isStatic
        });
        result.introducedScopes.emplace(initializerDecl, scope);
    }
} // javac
