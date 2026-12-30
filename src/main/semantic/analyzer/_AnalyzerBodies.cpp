//
// Created by NHCM on 2026/12/12.
//

#include <algorithm>
#include <limits>
#include <utility>

#include "SemanticAnalyzer.h"
#include "main/bytecode/defs/AttributeDef.h"

namespace javac::semantic
{
    static bool signaturePolymorphic(const SemanticResult& result, SymbolId method)
    {
        const auto& symbol = result.requireSymbol(method);
        if (!jcutils::contains(symbol.modifiers, FlagType::Native))
            return false;
        const auto& owner = result.requireTypeSymbol(symbol.owner).binaryName;
        return owner == u"java.lang.invoke.MethodHandle" || owner == u"java.lang.invoke.VarHandle";
    }

    // Only the immediately enclosing cast or expression statement changes the
    // return descriptor of a signature-polymorphic Object-returning call.
    static bool setPolymorphicReturn(SemanticResult& result, const ast::Expr* expr, TypeId type)
    {
        const auto* call = dynamic_cast<const ast::CallExpr*>(expr);
        if (!call || type == TypeId::Invalid)
            return false;
        auto entry = result.invocations.find(call);
        if (entry == result.invocations.end())
            return false;
        auto& invocation = entry->second;
        const auto* target = std::get_if<SymbolId>(&invocation.target);
        if (!target || !signaturePolymorphic(result, *target))
            return false;
        auto& method = std::get<ExecutableSymbol>(result.symbols.at(*target).data);
        const auto* declared = std::get_if<DeclaredType>(&result.requireType(method.returnType));
        if (method.isVarargs || !declared || result.requireTypeSymbol(declared->declaration).binaryName != JAVA_LANG_OBJECT)
            return false;
        method.returnType = invocation.signature.returnType = type;
        result.expressions[expr].type = type;
        return true;
    }

    // A missing result leaves completion to a control-flow analysis pass.
    opt<bool> SemanticAnalyzer::completesNormally(const ast::Statement& statement) const
    {
        if (const auto known = statementCompletion.find(&statement); known != statementCompletion.end())
        {
            return known->second;
        }
        if (dynamic_cast<const ast::YieldStatement*>(&statement) || dynamic_cast<const ast::ReturnStatement*>(&statement) || dynamic_cast<const ast::ThrowStatement*>(&statement)
            || dynamic_cast<const ast::BreakStatement*>(&statement) || dynamic_cast<const ast::ContinueStatement*>(&statement))
        {
            return false;
        }
        if (dynamic_cast<const ast::GotoStatement*>(&statement))
            return false;
        if (const auto* block = dynamic_cast<const ast::BlockStatement*>(&statement))
        {
            if (block->statements.empty())
            {
                return true;
            }
            return completesNormally(*block->statements.back());
        }
        if (const auto* branch = dynamic_cast<const ast::IfStatement*>(&statement))
        {
            if (!branch->elseBranch)
            {
                return true;
            }
            const opt<bool> left = completesNormally(*branch->thenBranch);
            const opt<bool> right = completesNormally(*branch->elseBranch);
            if (left.value_or(false) || right.value_or(false))
            {
                return true;
            }
            return left && right ? opt<bool>{false} : std::nullopt;
        }
        if (dynamic_cast<const ast::ExprStatement*>(&statement) || dynamic_cast<const ast::DeclStatement*>(&statement)
            || dynamic_cast<const ast::EmptyStatement*>(&statement) || dynamic_cast<const ast::AssertStatement*>(&
                statement) || dynamic_cast<const ast::EnhancedForStatement*>(&statement)
                || dynamic_cast<const ast::ConstructorCallStatement*>(&statement))
        {
            return true;
        }
        if (const auto* attempt = dynamic_cast<const ast::TryStatement*>(&statement))
        {
            opt finallyCompletes = true;
            if (attempt->finallyBlock)
            {
                finallyCompletes = completesNormally(*attempt->finallyBlock);
            }
            if (finallyCompletes == false)
            {
                return false;
            }
            const opt<bool> body = completesNormally(*attempt->tryBlock);
            bool mayComplete = body.value_or(false);
            bool unknown = !body.has_value();
            for (const ast::CatchClause& clause : attempt->catches)
            {
                const opt<bool> handler = completesNormally(*clause.body);
                mayComplete |= handler.value_or(false);
                unknown |= !handler.has_value();
            }
            if (mayComplete && finallyCompletes == true)
            {
                return true;
            }
            if (!mayComplete && !unknown)
            {
                return false;
            }
        }
        if (const auto* monitor = dynamic_cast<const ast::SynchronizedStatement*>(&statement))
        {
            return completesNormally(*monitor->body);
        }
        return std::nullopt;
    }

    opt<bool> SemanticAnalyzer::constantCondition(const ast::Expr* expression) const
    {
        if (expression)
        {
            if (const ExpressionInfo* known = findConstantExpr(*expression))
            {
                if (const jboolean* value = std::get_if<jboolean>(&*known->constantValue))
                {
                    return *value;
                }
            }
        }
        return std::nullopt;
    }

    ScopeId SemanticAnalyzer::fieldInitializerScope(SymbolId field, const ast::ASTNode& declaration)
    {
        if (const auto entry = result.introducedScopes.find(&declaration); entry != result.introducedScopes.end())
        {
            return entry->second;
        }

        const SymbolRecord& symbol = querySymbol(field);
        const ScopeId scope =
            addScope(ScopeRecord{
                .kind = ScopeKind::Initializer,
                .parent = queryAsTypeSymbol(symbol.owner).memberScope,
                .owner = field,
                .staticContext = jcutils::contains(symbol.modifiers, FlagType::Static)
            });
        result.introducedScopes.emplace(&declaration, scope);
        return scope;
    }

    bool SemanticAnalyzer::isStaticContext(const ScopeRecord& scope)
    {
        return scope.staticContext
            || (scope.kind == ScopeKind::Executable
                && jcutils::contains(querySymbol(scope.owner).modifiers, FlagType::Static));
    }

    bool SemanticAnalyzer::hasEnclosingInstance(SymbolId owner, ScopeId scope)
    {
        SymbolId constructing = SymbolId::Invalid;
        for (; scope != ScopeId::Invalid; scope = queryScope(scope).parent)
        {
            const ScopeRecord& record = queryScope(scope);
            if (isStaticContext(record))
            {
                return false;
            }
            if (record.kind == ScopeKind::ConstructorArguments)
            {
                constructing = querySymbol(record.owner).owner;
            }
            if (record.kind == ScopeKind::Type)
            {
                if (record.owner != constructing && isSubtypeOf(record.owner, owner))
                {
                    return true;
                }
                if (jcutils::contains(querySymbol(record.owner).modifiers, FlagType::Static))
                {
                    return false;
                }
            }
        }
        return false;
    }

    void SemanticAnalyzer::analyzeBodies(SourceUnitId unitId)
    {
        const SourceUnit& unit = querySourceUnit(unitId);
        if (unit.tree->packageDecl)
            checkAnnotations(unit.tree->packageDecl->annotations, unitId, unit.scope, {u"PACKAGE"});
        if (unit.tree->moduleDecl)
            checkAnnotations(unit.tree->moduleDecl->annotations, unitId, unit.scope, {u"MODULE"});
        for (const uptr<ast::Decl>& declaration : unit.tree->decls)
        {
            if (const auto* type = dynamic_cast<const ast::TypeDecl*>(declaration.get()))
            {
                analyzeTypeBodies(*type, unitId);
            }
        }
    }

    void SemanticAnalyzer::analyzeTypeBodies(const ast::TypeDecl& type, SourceUnitId unitId)
    {
        const SymbolId id = result.declarations.at(&type);
        const ScopeId scope = queryAsTypeSymbol(id).memberScope;
        if (dynamic_cast<const ast::AnnotationDecl*>(&type))
            checkAnnotations(type.modifiers, unitId, scope, {u"ANNOTATION_TYPE", u"TYPE", u"TYPE_USE"}, id);
        else
            checkAnnotations(type.modifiers, unitId, scope, {u"TYPE", u"TYPE_USE"}, id);
        if (const auto* enumeration = dynamic_cast<const ast::EnumDecl*>(&type))
        {
            ensureConstructors(id);
            for (const auto& constant : enumeration->constants)
            {
                checkAnnotations(constant.annotations, unitId, scope, {u"FIELD"});
                const auto field = result.declarations.at(&constant);
                const auto base = queryAsVariableSymbol(field).type;
                const auto initializer = fieldInitializerScope(field, constant);
                resolveConstructor(constant, base, {}, constant.constructorArgs, unitId, initializer, false);
                if (constant.members)
                {
                    // The declaration belongs to the field. The anonymous body has its own type scope.
                    result.introducedScopes.erase(&constant);
                    analyzeAnonymousBody(constant, *constant.members, base, unitId, scope);
                }
            }
        }
        if (const auto* record = dynamic_cast<const ast::RecordDecl*>(&type))
        {
            const auto invalid = [&](const ast::ASTNode& site, ustr message)
            {
                noticeError(SemanticErrorKind::InvalidOperand, unitId, site.range, {}, {}, std::nullopt, smove(message));
            };
            std::vector<TypeId> components;
            for (const auto& component : record->components)
            {
                constexpr ustr_view forbidden[] = {u"clone", u"finalize", u"getClass", u"hashCode",
                    u"notify", u"notifyAll", u"toString", u"wait"};
                if (std::ranges::find(forbidden, component.name) != std::end(forbidden))
                    invalid(component, u"illegal record component name");
                auto componentType = resolveType(component.type, unitId, scope);
                if (componentType != TypeId::Invalid && component.varargs)
                    componentType = addType(ArrayType{.component = componentType});
                components.push_back(componentType);
                checkAnnotations(component.annotations, unitId, scope,
                                 {u"RECORD_COMPONENT", u"FIELD", u"METHOD", u"PARAMETER", u"TYPE_USE"});
                if (component.varargs)
                    checkAnnotations(component.varargs->annotations, unitId, scope, {u"TYPE_USE"});
            }
            const auto visibility = [](const auto& modifiers)
            {
                if (jcutils::contains(modifiers, FlagType::Public)) return 3;
                if (jcutils::contains(modifiers, FlagType::Protected)) return 2;
                if (jcutils::contains(modifiers, FlagType::Private)) return 0;
                return 1;
            };
            for (const auto& member : record->members)
            {
                const auto memberId = result.findDeclarationId(*member);
                if (!memberId || !member->range)
                    continue;
                const auto& symbol = querySymbol(*memberId);
                if (const auto* method = dynamic_cast<const ast::MethodDecl*>(member.get());
                    method && method->parameters.empty())
                {
                    const auto found = std::ranges::find(record->components, method->name, &ast::RecordComponent::name);
                    if (found == record->components.end())
                        continue;
                    const auto type = components[found - record->components.begin()];
                    const auto& executable = queryAsExecutableSymbol(*memberId);
                    if (visibility(symbol.modifiers) != 3 || jcutils::contains(symbol.modifiers, FlagType::Static)
                        || !executable.typeParameters.empty() || !executable.thrownTypes.empty()
                        || (type != TypeId::Invalid && executable.returnType != TypeId::Invalid
                            && !sameInvocationType(type, executable.returnType)))
                        invalid(*method, u"record accessor must be a public instance method with the component type");
                }
                if (const auto* ctor = dynamic_cast<const ast::ConstructorDecl*>(member.get()))
                {
                    const auto* invocation = explicitConstructorCall(*ctor);
                    if (invocation && !invocation->isSuper)
                        continue;
                    const auto& executable = queryAsExecutableSymbol(*memberId);
                    if (invocation || visibility(symbol.modifiers) < visibility(querySymbol(id).modifiers)
                        || !executable.typeParameters.empty() || !executable.thrownTypes.empty()
                        || executable.parameters.size() != components.size())
                    {
                        invalid(*ctor, u"invalid canonical constructor or missing delegation to another record constructor");
                        continue;
                    }
                    for (size_t i = 0; i < components.size(); ++i)
                    {
                        const auto parameter = executable.parameters[i];
                        const auto actual = queryAsVariableSymbol(parameter).type;
                        if (querySymbol(parameter).name != record->components[i].name
                            || ctor->parameters[i]->varargs.has_value() != record->components[i].varargs.has_value()
                            || (components[i] != TypeId::Invalid && actual != TypeId::Invalid
                                && !sameInvocationType(actual, components[i])))
                            invalid(*ctor, u"canonical constructor parameters must match the record components");
                    }
                }
            }
        }
        analyzeMemberBodies(type, type.members, id, unitId);
    }

    const ast::ConstructorCallStatement* SemanticAnalyzer::explicitConstructorCall(
        const ast::ConstructorDecl& constructor) const
    {
        if (constructor.body && !constructor.isCompact)
        {
            for (const auto& statement : constructor.body->statements)
            {
                if (const auto* call = dynamic_cast<const ast::ConstructorCallStatement*>(statement.get()))
                    return call;
                if (sourceLevel < LangLevel::TwentyFive)
                    break;
            }
        }
        return nullptr;
    }

    void SemanticAnalyzer::checkExecutableParameter(const ast::ParameterDecl& parameter, SourceUnitId unit, ScopeId scope)
    {
        if (parameter.type && parameter.type->objectType != ast::ObjectType::Inferred)
            checkAnnotations(parameter.modifiers, unit, scope, {u"PARAMETER", u"TYPE_USE"});
        else
            checkAnnotations(parameter.modifiers, unit, scope, {u"PARAMETER"});
        for (const auto& dimension : parameter.dimensions)
            checkAnnotations(dimension.annotations, unit, scope, {u"TYPE_USE"});
        if (parameter.varargs)
            checkAnnotations(parameter.varargs->annotations, unit, scope, {u"TYPE_USE"});
    }

    void SemanticAnalyzer::analyzeMethodBody(const ast::MethodDecl& method, SourceUnitId unitId)
    {
        const ScopeId scope = result.introducedScopes.at(&method);
        const SymbolId id = result.declarations.at(&method);
        const TypeId returnType = queryAsExecutableSymbol(id).returnType;
        if (returnType == typeVoid())
            checkAnnotations(method.modifiers, unitId, scope, {u"METHOD"}, id);
        else
            checkAnnotations(method.modifiers, unitId, scope, {u"METHOD", u"TYPE_USE"}, id);
        for (const auto& parameter : method.parameters)
            checkExecutableParameter(*parameter, unitId, scope);
        for (const auto& dimension : method.returnDimensions)
            checkAnnotations(dimension.annotations, unitId, scope, {u"TYPE_USE"});
        if (queryAsExecutableSymbol(id).kind == ExecutableKind::AnnotationElement)
            checkAnnotationElement(method, id, unitId, scope);
        analyzeStatement(method.body.get(), unitId, scope);
        if (method.body && returnType != TypeId::Invalid && returnType != typeVoid()
            && completesNormally(*method.body).value_or(false))
        {
            opt<SourceRange> range = method.body->range;
            if (range && range->end.offsetInFile > range->begin.offsetInFile)
            {
                range->begin = range->end;
                --range->begin.offsetInFile;
                if (range->begin.column > 1)
                    --range->begin.column;
            }
            noticeError(SemanticErrorKind::MissingReturn, unitId, range, {id});
        }
    }

    void SemanticAnalyzer::analyzeMemberBodies(const ast::ASTNode& type, std::span<const uptr<ast::Decl>> members,
                                               SymbolId typeId, SourceUnitId unitId, bool implicitConstructor)
    {
        const TypeSymbol& typeSymbol = queryAsTypeSymbol(typeId);
        checkInheritedMethods(type, typeId, unitId);
        bool hasConstructor = false;
        for (const uptr<ast::Decl>& member : members)
        {
            if (const auto* nested = dynamic_cast<const ast::TypeDecl*>(member.get()))
            {
                analyzeTypeBodies(*nested, unitId);
            } else if (const auto* field = dynamic_cast<const ast::FieldDecl*>(member.get()))
            {
                checkAnnotations(field->modifiers, unitId, typeSymbol.memberScope, {u"FIELD", u"TYPE_USE"});
                for (const ast::VariableDeclarator& declaration : field->declarators)
                {
                    for (const auto& dimension : declaration.dimensions)
                        checkAnnotations(dimension.annotations, unitId, typeSymbol.memberScope, {u"TYPE_USE"});
                    if (!declaration.initializer)
                    {
                        continue;
                    }

                    const SymbolId owner = result.declarations.at(&declaration);
                    const ScopeId fieldScope = fieldInitializerScope(owner, declaration);
                    analyzeInitializer(declaration.initializer.get(), queryAsVariableSymbol(owner).type, unitId,
                                       fieldScope);
                }
            } else if (const auto* method = dynamic_cast<const ast::MethodDecl*>(member.get()))
            {
                analyzeMethodBody(*method, unitId);
            } else if (const auto* constructor =
                dynamic_cast<const ast::ConstructorDecl*>(member.get()))
            {
                hasConstructor = true;
                const ScopeId scope = result.introducedScopes.at(constructor);
                checkAnnotations(constructor->modifiers, unitId, scope, {u"CONSTRUCTOR", u"TYPE_USE"},
                                 result.declarations.at(constructor));
                for (const auto& parameter : constructor->parameters)
                    checkExecutableParameter(*parameter, unitId, scope);
                if ((typeSymbol.kind == TypeDeclarationKind::Class || typeSymbol.kind == TypeDeclarationKind::Record) && constructor->body
                    && !explicitConstructorCall(*constructor))
                {
                    resolveConstructor(*constructor, typeSymbol.superclass, {}, {}, unitId, scope, true);
                }

                analyzeStatement(constructor->body.get(), unitId, scope);
            } else if (const auto* initializer =
                dynamic_cast<const ast::InitializerDecl*>(member.get()))
            {
                analyzeStatement(initializer->body.get(), unitId, result.introducedScopes.at(initializer));
                if (initializer->body && completesNormally(*initializer->body) == false)
                {
                    noticeError(SemanticErrorKind::InitializerCannotComplete, unitId, initializer->body->range);
                }
            }
        }

        if (implicitConstructor && !hasConstructor && typeSymbol.kind == TypeDeclarationKind::Class)
        {
            resolveConstructor(type, typeSymbol.superclass, {}, {}, unitId, typeSymbol.memberScope, true);
        }
    }

    TypeId SemanticAnalyzer::analyzeExpression(const ast::Expr* input, SourceUnitId sourceUnitId, ScopeId scopeId,
                                               TypeId expected, bool assignmentTarget)
    {
        if (!input)
        {
            return TypeId::Invalid;
        }

        const std::size_t errorsBefore = result.errors.size();
        TypeId type = resolveExpressionType(*input, sourceUnitId, scopeId, expected, assignmentTarget);
        if (!assignmentTarget)
        {
            type = captureConversion(*input, type);
        }
        if (!probingLambdaBody)
        {
            if (result.errors.size() == errorsBefore)
            {
                result.expressions[input].type = type;
                if (!assignmentTarget && type != TypeId::Invalid)
                {
                    auto constant = evalConstantValue(input, sourceUnitId, scopeId, true);
                    result.expressions[input].constantValue = smove(constant);
                }
                if (isType(type, JAVA_LANG_STRING))
                {
                    if (const auto* add = dynamic_cast<const ast::ArithmeticExpr*>(input);
                        add && add->op == ast::ArithmeticOp::Add)
                    {
                        stringConcatUnits.try_emplace(querySourceUnit(sourceUnitId).module, sourceUnitId);
                    }
                    else if (const auto* assign = dynamic_cast<const ast::AssignExpr*>(input);
                        assign && assign->op == ast::AssignOp::PlusAssign)
                    {
                        stringConcatUnits.try_emplace(querySourceUnit(sourceUnitId).module, sourceUnitId);
                    }
                }
            }
            else
            {
                result.expressions[input].type = TypeId::Invalid;
            }
        }
        return type;
    }

    bool SemanticAnalyzer::canAssign(const ast::Expr& input, TypeId source, TypeId target,
        SourceUnitId sourceUnitId, ScopeId scopeId)
    {
        if (canInvokeWith(source, target, true))
        {
            return true;
        }

        const PrimitiveType* primitive = std::get_if<PrimitiveType>(&queryType(target));
        const TypeRecord& sourceType = queryType(source);
        const PrimitiveType* sourcePrimitive = std::get_if<PrimitiveType>(&sourceType);
        if (!sourcePrimitive || (*sourcePrimitive != PrimitiveType::Byte && *sourcePrimitive != PrimitiveType::Short
            && *sourcePrimitive != PrimitiveType::Char && *sourcePrimitive != PrimitiveType::Int))
        {
            return false;
        }

        opt<PrimitiveType> narrow;
        if (primitive)
        {
            narrow = *primitive;
        }
        else if (const DeclaredType* boxed = std::get_if<DeclaredType>(&queryType(target)))
        {
            narrow = unboxedPrimitiveType(queryAsTypeSymbol(boxed->declaration).canonicalName);
        }

        if (!narrow || (*narrow != PrimitiveType::Byte && *narrow != PrimitiveType::Short && *narrow !=
            PrimitiveType::Char))
        {
            return false;
        }

        const opt<ConstantValue> value = evalConstantValue(&input, sourceUnitId, scopeId);
        return value && implicitPrimitiveConvert(*value, *narrow).has_value();
    }

    opt<CollectionInitializer> SemanticAnalyzer::recordInitializer(TypeId target, SymbolId owner,
        SourceUnitId unit, ScopeId scope)
    {
        std::vector<ustr> descriptors;
        std::vector<ustr> components;
        if (const auto* origin = std::get_if<SourceDeclaration>(&querySymbol(owner).origin))
        {
            const auto& record = dynamic_cast<const ast::RecordDecl&>(*origin->node);
            for (const auto& component : record.components)
            {
                auto descriptor = erasedParameterType(resolveType(component.type, origin->unit,
                    queryAsTypeSymbol(owner).memberScope, false));
                if (!descriptor)
                    return std::nullopt;
                descriptors.push_back(component.varargs ? u"[" + *descriptor : smove(*descriptor));
                components.push_back(component.name);
            }
        }
        else if (const auto* origin = std::get_if<ClassFileDeclaration>(&querySymbol(owner).origin))
        {
            auto name = queryAsTypeSymbol(owner).binaryName;
            std::ranges::replace(name, u'.', u'/');
            const auto* located = classpathReader.readClass(name, origin->container);
            const auto* attribute = located ? located->file.findAttribute<bc::RecordAttr>() : nullptr;
            if (!attribute)
                return std::nullopt;
            HexReader reader(attribute->bytes());
            const auto count = reader.readU2();
            for (std::size_t i = 0; i < count; ++i)
            {
                const auto component = located->file.utf8At(reader.readU2());
                const auto descriptor = located->file.utf8At(reader.readU2());
                if (!component || !descriptor)
                    return std::nullopt;
                components.emplace_back(*component);
                auto& normalized = descriptors.emplace_back(*descriptor);
                std::ranges::replace(normalized, u'/', u'.');
                const auto attributes = reader.readU2();
                for (std::size_t j = 0; j < attributes; ++j)
                {
                    reader.skip(2); // Attribute name.
                    reader.skip(reader.readU4());
                }
            }
        }
        else
            return std::nullopt;

        loadExternalMembers(owner);
        for (const auto constructor : queryAsTypeSymbol(owner).constructors)
        {
            const auto& executable = queryAsExecutableSymbol(constructor);
            if (executable.parameters.size() != descriptors.size()
                || !isMemberAccessible(constructor, unit, scope, target))
                continue;
            const auto matches = std::ranges::equal(executable.parameters, descriptors,
                [&](SymbolId parameter, const ustr& descriptor)
                {
                    return erasedParameterType(queryAsVariableSymbol(parameter).type) == descriptor;
                });
            if (!matches)
                continue;

            auto concrete = std::get<DeclaredType>(queryType(target));
            for (auto& argument : concrete.arguments)
            {
                if (const auto* wildcard = std::get_if<WildcardType>(&queryType(argument)))
                {
                    if (wildcard->kind == WildcardKind::Unbounded)
                    {
                        const auto object = resolveTypeSymbol(JAVA_LANG_OBJECT, unit);
                        if (object == SymbolId::Invalid)
                            return std::nullopt;
                        argument = addType(DeclaredType{.declaration = object});
                    }
                    else
                        argument = wildcard->bound;
                }
            }
            const auto recordType = addType(smove(concrete));
            if (!canInvokeWith(recordType, target, false))
                return std::nullopt;
            const auto bindings = receiverBindings(recordType);
            CollectionInitializer initializer{.constructor = constructor, .recordType = recordType,
                .recordComponents = smove(components)};
            for (const auto parameter : executable.parameters)
                initializer.elementTypes.push_back(substituteType(queryAsVariableSymbol(parameter).type, bindings));
            return initializer;
        }
        return std::nullopt;
    }

    opt<std::vector<std::size_t>> SemanticAnalyzer::recordArgumentOrder(const ast::ArrayInitializerExpr& initializer,
        const CollectionInitializer& record, SourceUnitId unit, bool reportErrors)
    {
        if (record.recordType == TypeId::Invalid)
            return std::nullopt;
        std::vector<std::size_t> order;
        std::vector<bool> seen(record.recordComponents.size());
        for (std::size_t i = 0; i < initializer.designators.size(); ++i)
        {
            const auto& name = initializer.designators[i];
            const auto found = std::ranges::find(record.recordComponents, name);
            const auto index = static_cast<std::size_t>(found - record.recordComponents.begin());
            if (found == record.recordComponents.end() || seen[index])
            {
                if (reportErrors)
                    noticeError(found == record.recordComponents.end()
                        ? SemanticErrorKind::InvalidRecordDesignator : SemanticErrorKind::DuplicateRecordDesignator,
                        unit, initializer.elements[i]->range, {}, {}, std::nullopt, name);
                return std::nullopt;
            }
            seen[index] = true;
            order.push_back(index);
        }
        if (const auto missing = std::ranges::find(seen, false); missing != seen.end())
        {
            if (reportErrors)
                noticeError(SemanticErrorKind::MissingRecordDesignator, unit, initializer.range,
                    {}, {}, std::nullopt, record.recordComponents[missing - seen.begin()]);
            return std::nullopt;
        }
        return order;
    }

    opt<CollectionInitializer> SemanticAnalyzer::braceInitializer(TypeId target, SourceUnitId unit, ScopeId scope)
    {
        if ((!allowImplicitNewCollection && !allowStructureBinding && !allowImplicitNewRecord)
            || target == TypeId::Invalid)
            return std::nullopt;
        const auto* declared = std::get_if<DeclaredType>(&queryType(target));
        if (!declared)
            return std::nullopt;
        if (allowImplicitNewRecord && queryAsTypeSymbol(declared->declaration).kind == TypeDeclarationKind::Record)
            return recordInitializer(target, declared->declaration, unit, scope);
        if (!allowImplicitNewCollection && !allowStructureBinding)
            return std::nullopt;
        const auto entry = resolveTypeSymbol(u"java.util.Map.Entry", unit);
        const auto entryType = entry == SymbolId::Invalid ? TypeId::Invalid : projectReceiver(target, entry);
        const bool isEntry = entryType != TypeId::Invalid;
        if (!isEntry && !allowImplicitNewCollection)
            return std::nullopt;
        if (isEntry && queryAsTypeSymbol(declared->declaration).kind != TypeDeclarationKind::Interface)
        {
            const auto& name = queryAsTypeSymbol(declared->declaration).binaryName;
            if (name != u"java.util.AbstractMap$SimpleEntry" && name != u"java.util.AbstractMap$SimpleImmutableEntry")
                return std::nullopt;
        }
        const auto map = resolveTypeSymbol(u"java.util.Map", unit);
        const auto collection = resolveTypeSymbol(u"java.util.Collection", unit);
        const auto mapType = map == SymbolId::Invalid ? TypeId::Invalid : projectReceiver(target, map);
        const bool isMap = mapType != TypeId::Invalid;
        const auto owner = isMap ? map : collection;
        const auto projected = isEntry ? entryType : isMap ? mapType
            : collection == SymbolId::Invalid ? TypeId::Invalid : projectReceiver(target, collection);
        if (projected == TypeId::Invalid)
            return std::nullopt;

        CollectionInitializer initializer;
        initializer.elementTypes = std::get<DeclaredType>(queryType(projected)).arguments;
        const auto object = resolveTypeSymbol(JAVA_LANG_OBJECT, unit);
        if (object == SymbolId::Invalid)
            return std::nullopt;
        const auto objectType = addType(DeclaredType{.declaration = object});
        initializer.elementTypes.resize(isMap || isEntry ? 2 : 1, objectType);
        for (auto& argument : initializer.elementTypes)
            if (const auto* wildcard = std::get_if<WildcardType>(&queryType(argument)))
                argument = wildcard->kind == WildcardKind::Unbounded ? objectType : wildcard->bound;

        auto implementation = declared->declaration;
        const auto kind = queryAsTypeSymbol(implementation).kind;
        if (kind == TypeDeclarationKind::Interface
            || jcutils::contains(querySymbol(implementation).modifiers, FlagType::Abstract))
        {
            const auto set = resolveTypeSymbol(u"java.util.Set", unit);
            const bool isSet = !isMap && set != SymbolId::Invalid && projectReceiver(target, set) != TypeId::Invalid;
            implementation = resolveTypeSymbol(isEntry ? u"java.util.AbstractMap.SimpleEntry"
                : isMap ? u"java.util.LinkedHashMap"
                : isSet ? u"java.util.LinkedHashSet" : u"java.util.ArrayList", unit);
            if (implementation == SymbolId::Invalid)
                return std::nullopt;
            const auto concrete = addType(DeclaredType{.declaration = implementation, .arguments = initializer.elementTypes});
            if (!canInvokeWith(concrete, target, false))
                return std::nullopt;
        }
        else if (kind != TypeDeclarationKind::Class || (declared->enclosingType != TypeId::Invalid
            && !jcutils::contains(querySymbol(implementation).modifiers, FlagType::Static)))
        {
            return std::nullopt;
        }

        ensureConstructors(implementation);
        for (const auto constructor : queryAsTypeSymbol(implementation).constructors)
        {
            const auto& executable = queryAsExecutableSymbol(constructor);
            if (executable.parameters.size() == (isEntry ? 2 : 0) && executable.externalEnclosingParameter == TypeId::Invalid
                && isMemberAccessible(constructor, unit, scope))
            {
                initializer.constructor = constructor;
                break;
            }
        }
        if (initializer.constructor == SymbolId::Invalid)
            return std::nullopt;
        if (isEntry)
            return initializer;
        for (const auto method : findMembers(owner, isMap ? u"put" : u"add", MemberKind::Method))
        {
            if (queryAsExecutableSymbol(method).parameters.size() == initializer.elementTypes.size())
            {
                initializer.insertion = method;
                return initializer;
            }
        }
        return std::nullopt;
    }

    TypeId SemanticAnalyzer::analyzeInitializer(const ast::Expr* input, TypeId target,
        SourceUnitId sourceUnitId, ScopeId scopeId)
    {
        if (!input)
        {
            return TypeId::Invalid;
        }
        const ast::Expr* poly = polyArgument(input);
        if (const auto* lambda = dynamic_cast<const ast::LambdaExpr*>(poly);
            lambda && target != TypeId::Invalid)
        {
            return analyzeLambda(*lambda, target, sourceUnitId, scopeId);
        }
        if (const auto* reference = dynamic_cast<const ast::MethodRefExpr*>(poly);
            reference && target != TypeId::Invalid)
        {
            return analyzeMethodReference(*reference, target, sourceUnitId, scopeId);
        }
        if (const auto* array = dynamic_cast<const ast::ArrayInitializerExpr*>(input))
        {
            if (target == TypeId::Invalid)
            {
                noticeError(SemanticErrorKind::InvalidInitializer, sourceUnitId, input->range);
                return TypeId::Invalid;
            }
            if (const ArrayType* type = std::get_if<ArrayType>(&queryType(target));
                type && array->designators.empty() && (!array->implicitCreation || allowImplicitNewArray)
                    && isReifiable(target))
            {
                const auto component = type->component;
                for (const uptr<ast::Expr>& element : array->elements)
                {
                    analyzeInitializer(element.get(), component, sourceUnitId, scopeId);
                }
                result.expressions[input].type = target;
                return target;
            }
            if (auto initializer = braceInitializer(target, sourceUnitId, scopeId);
                initializer && (array->designators.empty() || initializer->recordType != TypeId::Invalid))
            {
                const auto& types = initializer->elementTypes;
                if (!array->designators.empty())
                {
                    auto order = recordArgumentOrder(*array, *initializer, sourceUnitId, true);
                    if (!order)
                        return TypeId::Invalid;
                    for (std::size_t i = 0; i < order->size(); ++i)
                        analyzeInitializer(array->elements[i].get(), types[(*order)[i]], sourceUnitId, scopeId);
                    initializer->argumentParameterOrder = smove(*order);
                }
                else if (initializer->insertion == SymbolId::Invalid)
                {
                    if (array->elements.size() != types.size())
                    {
                        if (initializer->recordType != TypeId::Invalid)
                        {
                            const auto count = std::to_string(types.size());
                            noticeError(SemanticErrorKind::InvalidRecordInitializerArity, sourceUnitId, input->range,
                                {}, {target}, std::nullopt, ustr(count.begin(), count.end()));
                        }
                        else
                            noticeError(SemanticErrorKind::InvalidCollectionEntry, sourceUnitId, input->range);
                    }
                    else
                        for (std::size_t i = 0; i < types.size(); ++i)
                            analyzeInitializer(array->elements[i].get(), types[i], sourceUnitId, scopeId);
                }
                else for (const auto& element : array->elements)
                {
                    if (types.size() == 1)
                    {
                        analyzeInitializer(element.get(), types.front(), sourceUnitId, scopeId);
                        continue;
                    }
                    const auto* entry = dynamic_cast<const ast::ArrayInitializerExpr*>(element.get());
                    if (!entry || !entry->designators.empty() || entry->elements.size() != 2)
                    {
                        noticeError(SemanticErrorKind::InvalidCollectionEntry, sourceUnitId, element->range);
                        continue;
                    }
                    for (std::size_t i = 0; i < types.size(); ++i)
                        analyzeInitializer(entry->elements[i].get(), types[i], sourceUnitId, scopeId);
                }
                if (initializer->insertion != SymbolId::Invalid && !array->elements.empty())
                {
                    const auto owner = querySymbol(initializer->constructor).owner;
                    const auto& implementation = queryAsTypeSymbol(owner);
                    const auto& name = implementation.binaryName;
                    const bool hash = name == u"java.util.HashMap" || name == u"java.util.LinkedHashMap"
                        || name == u"java.util.HashSet" || name == u"java.util.LinkedHashSet";
                    if (hash || name == u"java.util.ArrayList" || name == u"java.util.Vector"
                        || name == u"java.util.ArrayDeque" || name == u"java.util.PriorityQueue")
                    {
                        const auto count = static_cast<std::uint64_t>(array->elements.size());
                        // Hash tables need room for the entries at their default 0.75 load factor.
                        const auto capacity = hash ? count + (count + 2) / 3 : count;
                        if (capacity <= std::numeric_limits<jint>::max())
                        {
                            for (const auto candidate : implementation.constructors)
                            {
                                const auto& constructor = queryAsExecutableSymbol(candidate);
                                if (constructor.parameters.size() == 1
                                    && queryAsVariableSymbol(constructor.parameters.front()).type == typeInt()
                                    && isMemberAccessible(candidate, sourceUnitId, scopeId))
                                {
                                    initializer->constructor = candidate;
                                    initializer->initialCapacity = static_cast<jint>(capacity);
                                    break;
                                }
                            }
                        }
                    }
                }
                for (const auto exception : queryAsExecutableSymbol(initializer->constructor).thrownTypes)
                    checkThrownException(exception, *input, sourceUnitId, scopeId);
                result.expressions[input].type = target;
                result.expressions[input].collectionInitializer = smove(initializer);
                return target;
            }
            if (const auto* declared = std::get_if<DeclaredType>(&queryType(target));
                allowImplicitNewRecord && declared && queryAsTypeSymbol(declared->declaration).kind == TypeDeclarationKind::Record)
            {
                noticeError(SemanticErrorKind::MissingRecordInitializerConstructor, sourceUnitId, input->range, {}, {target});
                return TypeId::Invalid;
            }
            noticeError(SemanticErrorKind::InvalidInitializer, sourceUnitId, input->range, {}, {target});
            return TypeId::Invalid;
        }

        const TypeId actual = analyzeExpression(input, sourceUnitId, scopeId, target);
        if (actual != TypeId::Invalid && target != TypeId::Invalid
            && !canAssign(*input, actual, target, sourceUnitId, scopeId))
        {
            noticeError(SemanticErrorKind::TypeMismatch, sourceUnitId, input->range, {}, {actual, target});
        }
        return actual;
    }

    TypeId SemanticAnalyzer::analyzeLambda(const ast::LambdaExpr& input, TypeId target,
        SourceUnitId sourceUnitId, ScopeId scopeId, std::vector<TypeId>* escaping)
    {
        const auto invalid = [&]
        {
            noticeError(SemanticErrorKind::InvalidLambda, sourceUnitId, input.range, {}, {target});
            return TypeId::Invalid;
        };
        const TypeId ground = lambdaTargetType(input, target, sourceUnitId, scopeId);
        std::vector<SymbolId> contracts;
        const opt<ExecutableSignature> signature = functionalSignature(ground, &contracts);
        if (!signature || signature->parameterTypes.size() != input.parameters.size())
        {
            return invalid();
        }

        const TypeId expected = signature->returnType;
        const SymbolId lambda = addSymbol(SymbolRecord{
            .owner = queryScope(scopeId).owner,
            .origin = SourceDeclaration{
                .unit = sourceUnitId,
                .node = &input
            },
            .data = ExecutableSymbol{
                .returnType = expected,
                .thrownTypes = signature->thrownTypes
            }
        });
        const ScopeId lambdaScope = addScope(ScopeRecord{
            .kind = ScopeKind::Lambda,
            .parent = scopeId,
            .owner = lambda
        });
        result.introducedScopes.emplace(&input, lambdaScope);
        ScopeNames& names = queryScope(lambdaScope).variables;
        for (std::size_t i = 0; i < input.parameters.size(); ++i)
        {
            const ast::ParameterDecl& parameter = *input.parameters[i];
            if (parameter.type && parameter.type->objectType != ast::ObjectType::Inferred)
                checkAnnotations(parameter.modifiers, sourceUnitId, lambdaScope, {u"PARAMETER", u"TYPE_USE"});
            else
                checkAnnotations(parameter.modifiers, sourceUnitId, lambdaScope, {u"PARAMETER"});
            for (const auto& dimension : parameter.dimensions)
                checkAnnotations(dimension.annotations, sourceUnitId, lambdaScope, {u"TYPE_USE"});
            if (parameter.varargs)
                checkAnnotations(parameter.varargs->annotations, sourceUnitId, lambdaScope, {u"TYPE_USE"});
            const TypeId parameterType = signature->parameterTypes[i];
            if (parameter.type && parameter.type->objectType != ast::ObjectType::Inferred)
            {
                TypeId written = resolveType(*parameter.type, sourceUnitId, lambdaScope);
                for (std::size_t depth = 0; written != TypeId::Invalid
                     && depth < parameter.dimensions.size() + parameter.varargs.has_value(); ++depth)
                {
                    written = addType(ArrayType{.component = written});
                }
                if (!sameInvocationType(written, parameterType))
                {
                    return invalid();
                }
            }
            addDeclaration(names, parameter, SymbolRecord{
                .name = parameter.name,
                .owner = lambda,
                .origin = SourceDeclaration{
                    .unit = sourceUnitId,
                    .node = &parameter
                },
                .data = VariableSymbol{
                    .kind = VariableKind::LambdaParameter,
                    .type = parameterType
                }
            });
            checkDuplicateDeclaration(names.at(parameter.name), sourceUnitId, parameter.range);
        }

        const ScopeId previousScope = exceptionProbeScope;
        std::vector<TypeId>* previousExceptions = exceptionProbeTypes;
        if (escaping)
        {
            exceptionProbeScope = lambdaScope;
            exceptionProbeTypes = escaping;
        }
        bool valid = true;
        if (input.blockBody)
        {
            analyzeStatement(input.blockBody.get(), sourceUnitId, lambdaScope);
            if (expected != TypeId::Invalid && expected != typeVoid()
                && completesNormally(*input.blockBody).value_or(false))
            {
                valid = false;
            }
        } else if (input.exprBody && expected == typeVoid())
        {
            const ast::Expr* body = input.exprBody.get();
            if (!dynamic_cast<const ast::AssignExpr*>(body) && !dynamic_cast<const ast::IncDecExpr*>(body)
                && !dynamic_cast<const ast::CallExpr*>(body) && !dynamic_cast<const ast::NewExpr*>(body))
            {
                valid = false;
            }
            else
            {
                analyzeExpression(body, sourceUnitId, lambdaScope);
            }
        } else
        {
            analyzeInitializer(input.exprBody.get(), expected, sourceUnitId, lambdaScope);
        }
        exceptionProbeScope = previousScope;
        exceptionProbeTypes = previousExceptions;
        if (!valid)
        {
            return invalid();
        }

        result.expressions[&input] = ExpressionInfo{.type = target, .targetType = target};
        result.functionalTargets.insert_or_assign(&input,
            FunctionalTarget{.groundType = ground, .signature = *signature, .contracts = smove(contracts)});
        return target;
    }

    void SemanticAnalyzer::analyzeCondition(const ast::Expr* input, SourceUnitId sourceUnitId, ScopeId scopeId)
    {
        const TypeId type = analyzeExpression(input, sourceUnitId, scopeId);
        if (type != TypeId::Invalid && !canInvokeWith(type, typeBoolean(), true))
        {
            noticeError(SemanticErrorKind::InvalidCondition, sourceUnitId, input->range, {}, {type});
        } else if (type != TypeId::Invalid)
        {
            result.expressions[input].constantValue = evalConstantValue(input, sourceUnitId, scopeId);
        }
    }

    std::vector<SymbolId> SemanticAnalyzer::structureMembers(TypeId receiver, SourceUnitId unit, ScopeId scope)
    {
        const auto* declared = std::get_if<DeclaredType>(&queryType(receiver));
        if (!declared)
            return {};
        const auto owner = declared->declaration;
        const auto entry = resolveTypeSymbol(u"java.util.Map.Entry", unit);
        std::vector<ustr> accessors;
        auto accessorOwner = owner;
        if (entry != SymbolId::Invalid && projectReceiver(receiver, entry) != TypeId::Invalid)
        {
            accessors = {u"getKey", u"getValue"};
            accessorOwner = entry;
        }
        else if (queryAsTypeSymbol(owner).kind == TypeDeclarationKind::Record)
        {
            if (const auto* origin = std::get_if<SourceDeclaration>(&querySymbol(owner).origin))
            {
                if (const auto* record = dynamic_cast<const ast::RecordDecl*>(origin->node))
                    for (const auto& component : record->components)
                        accessors.push_back(component.name);
            }
            else if (const auto* origin = std::get_if<ClassFileDeclaration>(&querySymbol(owner).origin))
            {
                auto name = queryAsTypeSymbol(owner).binaryName;
                std::ranges::replace(name, u'.', u'/');
                const auto* record = classpathReader.readClass(name, origin->container);
                const auto* attribute = record ? record->file.findAttribute<bc::RecordAttr>() : nullptr;
                if (!attribute)
                    return {};
                HexReader reader(attribute->bytes());
                const auto count = reader.readU2();
                for (std::size_t i = 0; i < count; ++i)
                {
                    const auto component = record->file.utf8At(reader.readU2());
                    if (!component)
                        return {};
                    accessors.emplace_back(*component);
                    reader.skip(2); // Component descriptor.
                    const auto attributes = reader.readU2();
                    for (std::size_t j = 0; j < attributes; ++j)
                    {
                        reader.skip(2); // Attribute name.
                        reader.skip(reader.readU4());
                    }
                }
            }
        }
        else
        {
            loadExternalMembers(owner);
            std::vector<SymbolId> fields;
            for (const auto& [name, declarations] : queryScope(queryAsTypeSymbol(owner).memberScope).variables)
            {
                for (const auto& declaration : declarations)
                {
                    const auto& symbol = querySymbol(declaration.symbol);
                    const auto* field = std::get_if<VariableSymbol>(&symbol.data);
                    if (!field || field->kind != VariableKind::Field || jcutils::contains(symbol.modifiers, FlagType::Static))
                        continue;
                    if (!isMemberAccessible(declaration.symbol, unit, scope, receiver))
                        return {};
                    fields.push_back(declaration.symbol);
                }
            }
            std::ranges::sort(fields); // Symbols are allocated in field declaration order.
            return fields;
        }
        std::vector<SymbolId> members;
        for (const auto& name : accessors)
        {
            const auto methods = findMembers(accessorOwner, name, MemberKind::Method);
            const auto found = std::ranges::find_if(methods, [&](SymbolId method)
            {
                return queryAsExecutableSymbol(method).parameters.empty()
                    && !jcutils::contains(querySymbol(method).modifiers, FlagType::Static)
                    && isMemberAccessible(method, unit, scope, receiver);
            });
            if (found == methods.end())
                return {};
            members.push_back(*found);
        }
        return members;
    }

    void SemanticAnalyzer::analyzeLocal(const ast::VariableDecl& declaration, SourceUnitId sourceUnitId,
        ScopeId scopeId)
    {
        const bool inferred = declaration.type.objectType == ast::ObjectType::Inferred;
        if (inferred)
            checkAnnotations(declaration.modifiers, sourceUnitId, scopeId, {u"LOCAL_VARIABLE"});
        else
            checkAnnotations(declaration.modifiers, sourceUnitId, scopeId, {u"LOCAL_VARIABLE", u"TYPE_USE"});
        const TypeId baseType = inferred ? TypeId::Invalid : resolveType(declaration.type, sourceUnitId, scopeId);
        ScopeRecord& scope = queryScope(scopeId);
        ScopeNames& names = scope.variables;
        std::vector<SymbolId> components;
        for (const ast::VariableDeclarator& declarator : declaration.declarators)
        {
            for (const auto& dimension : declarator.dimensions)
                checkAnnotations(dimension.annotations, sourceUnitId, scopeId, {u"TYPE_USE"});
            if (!allowVariableShadowing)
            {
                for (ScopeId current = scope.parent; current != ScopeId::Invalid; current = queryScope(current).parent)
                {
                    const ScopeRecord& enclosing = queryScope(current);
                    if (enclosing.kind == ScopeKind::Type)
                    {
                        break;
                    }
                    const auto entry = enclosing.variables.find(declarator.name);
                    if (entry != enclosing.variables.end() && !entry->second.empty())
                    {
                        noticeError(SemanticErrorKind::DuplicateDeclaration, sourceUnitId, declarator.range,
                                    {entry->second.front().symbol}, {}, std::nullopt, declarator.name);
                        break;
                    }
                }
            }
            TypeId type = baseType;
            for (std::size_t i = 0; i < declarator.dimensions.size() && type != TypeId::Invalid; ++i)
            {
                type = addType(ArrayType{.component = type});
            }

            std::vector<FlagType> modifiers;
            for (const ast::ModifierFlag& modifier : declaration.modifiers)
            {
                if (modifier.flagType)
                {
                    modifiers.push_back(*modifier.flagType);
                }
            }
            const SymbolId id =
                addDeclaration(names, declarator, SymbolRecord{
                    .name = declarator.name,
                    .owner = scope.owner,
                    .origin = SourceDeclaration{
                        .unit = sourceUnitId,
                        .node = &declarator
                    },
                    .modifiers = std::move(modifiers),
                    .data = VariableSymbol{
                        .kind = VariableKind::Local,
                        .type = type
                    }
                });
            checkDuplicateDeclaration(names.at(declarator.name), sourceUnitId, declarator.range);
            if (declarator.range)
            {
                names.at(declarator.name).back().visibleFrom = declarator.range->begin;
            }

            TypeId init = TypeId::Invalid;
            if (const auto* component = dynamic_cast<const ast::StructureComponentExpr*>(declarator.initializer.get()))
            {
                const auto receiver = result.requireDeclarationId(declaration.declarators.front());
                const auto receiverType = queryAsVariableSymbol(receiver).type;
                if (receiverType != TypeId::Invalid)
                {
                    if (const auto* array = std::get_if<ArrayType>(&queryType(receiverType)))
                        init = array->component;
                    else
                    {
                        if (component->index == 0)
                            components = structureMembers(receiverType, sourceUnitId, scopeId);
                        if (components.size() == component->count)
                        {
                            const auto member = components[component->index];
                            const auto& symbol = querySymbol(member);
                            const auto* field = std::get_if<VariableSymbol>(&symbol.data);
                            const auto memberType = field ? field->type : queryAsExecutableSymbol(member).returnType;
                            init = substituteType(memberType, receiverBindings(projectReceiver(receiverType, symbol.owner)));
                            result.expressions[component].structureMember = member;
                        }
                        else if (component->index == 0)
                        {
                            const auto count = std::to_string(component->count);
                            noticeError(SemanticErrorKind::InvalidStructureBinding, sourceUnitId, declaration.range,
                                {}, {receiverType}, std::nullopt, ustr(count.begin(), count.end()));
                        }
                    }
                }
                result.references[component] = receiver;
                result.expressions[component].type = init;
            }
            else
            {
                init = analyzeInitializer(declarator.initializer.get(), type, sourceUnitId, scopeId);
            }
            if (inferred)
            {
                if (const auto* special = init != TypeId::Invalid ? std::get_if<SpecialType>(&queryType(init)) : nullptr; special
                    && (*special == SpecialType::Null || *special == SpecialType::Void))
                {
                    noticeError(SemanticErrorKind::InvalidInferredLocalType, sourceUnitId, declarator.range, {}, {init});
                    init = TypeId::Invalid;
                }
                queryAsVariableSymbol(id).type = init;
            }
            const VariableSymbol& variable = queryAsVariableSymbol(id);
            if (declarator.initializer && init != TypeId::Invalid && variable.type != TypeId::Invalid
                && jcutils::contains(querySymbol(id).modifiers, FlagType::Final))
            {
                const opt<ConstantValue> value = evalConstantValue(declarator.initializer.get(), sourceUnitId, scopeId);
                if (value)
                {
                    if (const PrimitiveType* primitive = std::get_if<PrimitiveType>(&queryType(variable.type)))
                    {
                        queryAsVariableSymbol(id).constantValue = implicitPrimitiveConvert(*value, *primitive);
                    } else if (isType(variable.type, JAVA_LANG_STRING) && std::holds_alternative<ustr>(*value))
                    {
                        queryAsVariableSymbol(id).constantValue = value;
                    }
                }
            }
        }
    }

    TypeId SemanticAnalyzer::enhancedForElement(const ast::EnhancedForStatement& loop,
        TypeId iterable, SourceUnitId sourceUnitId)
    {
        if (iterable == TypeId::Invalid)
        {
            return TypeId::Invalid;
        }
        if (const ArrayType* array = std::get_if<ArrayType>(&queryType(iterable)))
        {
            return array->component;
        }
        const SymbolId iterableType = resolveTypeSymbol(JAVA_LANG_ITERABLE, sourceUnitId);
        const TypeId projected = projectReceiver(iterable, iterableType);
        if (projected == TypeId::Invalid)
        {
            return TypeId::Invalid;
        }
        const auto bind = [&](TypeId receiver, const ustr& name)
        {
            const auto owner = std::get<DeclaredType>(queryType(receiver)).declaration;
            for (SymbolId method : findMembers(owner, name, MemberKind::Method))
            {
                const auto& executable = queryAsExecutableSymbol(method);
                if (executable.parameters.empty() && querySymbol(method).owner == owner
                    && !jcutils::contains(querySymbol(method).modifiers, FlagType::Static))
                {
                    return InvocationInfo{
                        .target = method,
                        .receiverType = receiver,
                        .signature = {.returnType = substituteType(executable.returnType, receiverBindings(receiver))}
                    };
                }
            }
            return InvocationInfo{};
        };

        const TypeId receiver = captureConversion(*loop.iterableExpr, projected);
        auto iterator = bind(receiver, u"iterator");
        if (iterator.signature.returnType == TypeId::Invalid)
            return TypeId::Invalid;
        auto hasNext = bind(iterator.signature.returnType, u"hasNext");
        auto next = bind(iterator.signature.returnType, u"next");
        const TypeId element = next.signature.returnType;
        if (element != TypeId::Invalid && hasNext.signature.returnType != TypeId::Invalid)
            result.enhancedForInvocations.insert_or_assign(&loop,
                EnhancedForInvocations{smove(iterator), smove(hasNext), smove(next)});
        else
            return TypeId::Invalid;
        return element;
    }

    void SemanticAnalyzer::analyzePattern(const ast::Pattern& pattern, TypeId selector, SourceUnitId unit, ScopeId scope)
    {
        if (selector == TypeId::Invalid)
            return;
        const auto* binding = dynamic_cast<const ast::TypePattern*>(&pattern);
        const auto* record = dynamic_cast<const ast::RecordPattern*>(&pattern);
        if (!binding && !record)
            return;
        const auto& syntax = binding ? binding->type : record->type;
        auto type = syntax.objectType == ast::ObjectType::Inferred ? selector : resolveType(syntax, unit, scope);
        if (type == TypeId::Invalid)
            return;
        if (record && !syntax.nameParts.empty() && syntax.nameParts.back().typeArguments.empty())
        {
            const auto* from = std::get_if<DeclaredType>(&queryType(selector));
            const auto* to = std::get_if<DeclaredType>(&queryType(type));
            if (from && to && from->declaration == to->declaration)
                type = selector;
        }
        result.writtenTypes[&syntax] = type;
        if (binding && syntax.objectType != ast::ObjectType::Inferred && !isReifiable(type)
            && !canInvokeWith(selector, type, false)
            && (!canInvokeWith(type, selector, false) || !std::holds_alternative<DeclaredType>(queryType(selector))
                || std::get<DeclaredType>(queryType(selector)).arguments.empty()))
            noticeError(SemanticErrorKind::InvalidOperand, unit, pattern.range, {}, {selector, type}, std::nullopt, u"unchecked pattern");
        if (!sameInvocationType(selector, type) && (std::holds_alternative<PrimitiveType>(queryType(type))
            || std::holds_alternative<PrimitiveType>(queryType(selector)) || !canCastReference(selector, type)))
            noticeError(SemanticErrorKind::InvalidOperand, unit, pattern.range, {}, {selector, type}, std::nullopt, u"pattern");
        if (binding)
        {
            if (binding->name == u"_")
                return;
            if (result.declarations.contains(binding))
            {
                queryScope(scope).variables[binding->name].push_back({result.declarations.at(binding)});
                return;
            }
            for (auto parent = queryScope(scope).parent; parent != ScopeId::Invalid; parent = queryScope(parent).parent)
            {
                const auto& enclosing = queryScope(parent);
                if (enclosing.kind == ScopeKind::Type || allowVariableShadowing)
                    break;
                if (const auto found = enclosing.variables.find(binding->name);
                    found != enclosing.variables.end() && !found->second.empty())
                {
                    noticeError(SemanticErrorKind::DuplicateDeclaration, unit, binding->range,
                        {found->second.front().symbol}, {}, std::nullopt, binding->name);
                    break;
                }
            }
            auto& names = queryScope(scope).variables;
            std::vector<FlagType> modifiers;
            for (const auto& modifier : binding->modifiers)
                if (modifier.flagType)
                    modifiers.push_back(*modifier.flagType);
            addDeclaration(names, *binding, SymbolRecord{.name = binding->name, .owner = queryScope(scope).owner,
                .origin = SourceDeclaration{.unit = unit, .node = binding}, .modifiers = std::move(modifiers),
                .data = VariableSymbol{.kind = VariableKind::Pattern, .type = type}});
            checkDuplicateDeclaration(names.at(binding->name), unit, binding->range);
            return;
        }
        const auto* declared = std::get_if<DeclaredType>(&queryType(type));
        if (!declared || queryAsTypeSymbol(declared->declaration).kind != TypeDeclarationKind::Record)
        {
            noticeError(SemanticErrorKind::InvalidOperand, unit, pattern.range, {}, {type}, std::nullopt, u"record pattern");
            return;
        }
        const auto accessors = structureMembers(type, unit, scope);
        if (accessors.size() != record->components.size())
        {
            noticeError(SemanticErrorKind::InvalidOperand, unit, pattern.range, {}, {type}, std::nullopt, u"record pattern arity");
            return;
        }
        for (size_t i = 0; i < accessors.size(); ++i)
        {
            const auto& child = *record->components[i];
            result.references[&child] = accessors[i];
            const auto memberType = queryAsExecutableSymbol(accessors[i]).returnType;
            analyzePattern(child, substituteType(memberType, receiverBindings(type)), unit, scope);
        }
    }

    // A pattern introduces a binding only on paths where its test succeeded.
    ScopeId SemanticAnalyzer::patternScope(const ast::Expr* condition, bool matched, ScopeId parent, bool exportNames)
    {
        condition = ast::unparenthesizedExpr(condition);
        if (const auto* unary = dynamic_cast<const ast::UnaryExpr*>(condition); unary && unary->op == ast::UnaryOp::Not)
            return patternScope(unary->operand.get(), !matched, parent, exportNames);
        if (const auto* logical = dynamic_cast<const ast::LogicalExpr*>(condition);
            logical && matched == (logical->op == ast::LogicalOp::And))
        {
            const auto left = patternScope(logical->left.get(), matched, parent, exportNames);
            return patternScope(logical->right.get(), matched, left, exportNames);
        }
        const auto* test = dynamic_cast<const ast::InstanceOfExpr*>(condition);
        if (!matched || !test || !test->pattern)
            return parent;
        const auto scope = exportNames ? parent : addScope(ScopeRecord{.kind = ScopeKind::Block,
            .parent = parent, .owner = queryScope(parent).owner});
        const auto expose = [&](auto&& self, const ast::Pattern& node) -> void
        {
            if (const auto id = result.findDeclarationId(node))
                queryScope(scope).variables[querySymbol(*id).name].push_back({*id});
            if (const auto* record = dynamic_cast<const ast::RecordPattern*>(&node))
                for (const auto& child : record->components)
                    self(self, *child);
        };
        expose(expose, *test->pattern);
        return scope;
    }

    void SemanticAnalyzer::analyzeYield(const ast::Expr& value, SourceUnitId unit, ScopeId scope)
    {
        if (switchResults.empty())
        {
            noticeError(SemanticErrorKind::InvalidOperand, unit, value.range, {}, {}, std::nullopt, u"yield outside switch expression");
            return;
        }
        const auto target = switchResults.back().target;
        const auto actual = target == TypeId::Invalid ? analyzeExpression(&value, unit, scope)
            : analyzeInitializer(&value, target, unit, scope);
        if (actual == typeVoid())
            noticeError(SemanticErrorKind::InvalidOperand, unit, value.range, {}, {}, std::nullopt, u"void switch result");
        switchResults.back().values.push_back(actual);
    }

    TypeId SemanticAnalyzer::analyzeSwitch(const ast::SwitchStatement* switchStmt, const ast::SwitchExpr* expression,
        TypeId expected, SourceUnitId sourceUnitId, ScopeId scopeId)
    {
        const ast::ASTNode& node = expression ? static_cast<const ast::ASTNode&>(*expression) : *switchStmt;
        const auto& selectorExpr = expression ? expression->selectorExpr : switchStmt->selectorExpr;
        const auto& cases = expression ? expression->cases : switchStmt->cases;
        const TypeId selector = analyzeExpression(selectorExpr.get(), sourceUnitId, scopeId);
        const bool enhanced = std::ranges::any_of(cases, [](const auto& branch)
        {
            return std::ranges::any_of(branch.labels, [](const auto& label)
            {
                return !label.patterns.empty() || std::ranges::any_of(label.caseExprs, [](const auto& value)
                    { return dynamic_cast<const ast::NullExpr*>(value.get()) != nullptr; });
            });
        });
        std::vector<TypeId> covered;
        bool sawNull = false;
        bool totalPattern = false;
        SymbolId enumeration = SymbolId::Invalid;
        opt<PrimitiveType> numeric;
        bool string = false;
        if (selector != TypeId::Invalid)
        {
            const TypeRecord& type = queryType(selector);
            if (const DeclaredType* declared = std::get_if<DeclaredType>(&type))
            {
                const TypeSymbol& symbol = queryAsTypeSymbol(declared->declaration);
                if (symbol.kind == TypeDeclarationKind::Enum)
                {
                    enumeration = declared->declaration;
                }
                numeric = unboxedPrimitiveType(symbol.canonicalName);
                string = symbol.canonicalName == JAVA_LANG_STRING;
            } else if (const PrimitiveType* primitive = std::get_if<PrimitiveType>(&type))
            {
                numeric = *primitive;
            }
            if (numeric != PrimitiveType::Byte && numeric != PrimitiveType::Short
                && numeric != PrimitiveType::Char && numeric != PrimitiveType::Int)
            {
                numeric = std::nullopt;
            }
            if ((!numeric && !string && enumeration == SymbolId::Invalid && !enhanced)
                || (enhanced && std::holds_alternative<PrimitiveType>(type)))
            {
                noticeError(SemanticErrorKind::InvalidSwitchSelector, sourceUnitId, selectorExpr->range,
                            {}, {selector});
            }
        }

        if (enumeration != SymbolId::Invalid)
        {
            const SymbolId base = resolveTypeSymbol(JAVA_LANG_ENUM, sourceUnitId);
            if (base != SymbolId::Invalid)
                loadExternalMembers(base);
        }
        if (enumeration != SymbolId::Invalid || string)
        {
            const SymbolId text = resolveTypeSymbol(JAVA_LANG_STRING, sourceUnitId);
            if (text != SymbolId::Invalid)
                loadExternalMembers(text);
        }

        std::vector<ConstantValue> seenValues;
        std::unordered_set<SymbolId> seenConstants;
        bool sawDefault = false;
        bool arrowRuleCompletes = false;
        bool unknownArrowCompletion = false;
        opt lastGroupCompletes = true;
        const ScopeId sharedScope = addScope(ScopeRecord{.kind = ScopeKind::Switch, .parent = scopeId,
            .owner = queryScope(scopeId).owner, .jumpTarget = switchStmt});
        result.introducedScopes.emplace(&node, sharedScope);
        if (expression)
            switchResults.push_back({expected, {}});
        for (const ast::SwitchCase& branch : cases)
        {
            const bool hasPattern = std::ranges::any_of(branch.labels, [](const auto& label)
                { return !label.patterns.empty(); });
            if (hasPattern && (branch.labels.size() != 1 || (&branch != &cases.front() && lastGroupCompletes == true)))
                noticeError(SemanticErrorKind::InvalidOperand, sourceUnitId, branch.range, {}, {}, std::nullopt,
                    u"illegal fall-through to a pattern");
            const auto switchScope = branch.ruleStatement || branch.ruleExpr || hasPattern
                ? addScope(ScopeRecord{.kind = ScopeKind::Block, .parent = sharedScope, .owner = queryScope(scopeId).owner})
                : sharedScope;
            for (const ast::SwitchLabel& label : branch.labels)
            {
                if (label.hasDefault && std::exchange(sawDefault, true))
                {
                    noticeError(SemanticErrorKind::DuplicateCaseLabel, sourceUnitId, label.range);
                }
                if (label.patterns.size() > 1)
                    noticeError(SemanticErrorKind::InvalidOperand, sourceUnitId, label.range, {}, {}, std::nullopt,
                        u"multiple bindings in one pattern label");
                for (const auto& pattern : label.patterns)
                {
                    analyzePattern(*pattern, selector, sourceUnitId, switchScope);
                    const auto* binding = dynamic_cast<const ast::TypePattern*>(pattern.get());
                    const auto* record = dynamic_cast<const ast::RecordPattern*>(pattern.get());
                    const auto* syntax = binding ? &binding->type : record ? &record->type : nullptr;
                    if (!syntax || !result.writtenTypes.contains(syntax))
                        continue;
                    const auto type = result.writtenTypes.at(syntax);
                    if (type == TypeId::Invalid || selector == TypeId::Invalid)
                        continue;
                    if (std::ranges::any_of(covered, [&](TypeId prior){ return canInvokeWith(type, prior, false); }))
                        noticeError(SemanticErrorKind::DuplicateCaseLabel, sourceUnitId, pattern->range);
                    analyzeCondition(label.guardExpr.get(), sourceUnitId, switchScope);
                    const auto guard = constantCondition(label.guardExpr.get());
                    if (guard == false)
                        noticeError(SemanticErrorKind::InvalidOperand, sourceUnitId, label.range, {}, {}, std::nullopt,
                            u"case guard is always false");
                    if (!label.guardExpr || guard == true)
                    {
                        const bool completeRecord = record && std::ranges::all_of(record->components, [&](const auto& part)
                        {
                            const auto* variable = dynamic_cast<const ast::TypePattern*>(part.get());
                            if (!variable)
                                return dynamic_cast<const ast::UnnamedPattern*>(part.get()) != nullptr;
                            const auto id = result.findReferenceId(*part);
                            if (!id || !result.writtenTypes.contains(&variable->type))
                                return false;
                            const auto component = substituteType(queryAsExecutableSymbol(*id).returnType, receiverBindings(type));
                            return canInvokeWith(component, result.writtenTypes.at(&variable->type), false);
                        });
                        if (binding || completeRecord)
                        {
                            covered.push_back(type);
                            totalPattern |= canInvokeWith(selector, type, false);
                        }
                    }
                }
                for (const uptr<ast::Expr>& value : label.caseExprs)
                {
                    if (dynamic_cast<const ast::NullExpr*>(value.get()))
                    {
                        analyzeExpression(value.get(), sourceUnitId, switchScope);
                        if (std::exchange(sawNull, true))
                            noticeError(SemanticErrorKind::DuplicateCaseLabel, sourceUnitId, value->range);
                        continue;
                    }
                    if (enumeration != SymbolId::Invalid)
                    {
                        std::vector<SymbolId> fields;
                        if (const auto* name = dynamic_cast<const ast::NameExpr*>(value.get()))
                        {
                            fields = findMembers(enumeration, name->name, MemberKind::Field);
                        }
                        if (fields.size() != 1 || queryAsVariableSymbol(fields.front()).kind !=
                            VariableKind::EnumConstant)
                        {
                            noticeError(SemanticErrorKind::InvalidCaseLabel, sourceUnitId, value->range, {},
                                        {selector});
                        } else
                        {
                            result.references.emplace(value.get(), fields.front());
                            result.expressions[value.get()].type = selector;
                            if (!seenConstants.insert(fields.front()).second)
                            {
                                noticeError(SemanticErrorKind::DuplicateCaseLabel, sourceUnitId, value->range);
                            }
                        }
                        continue;
                    }
                    const TypeId actual = analyzeExpression(value.get(), sourceUnitId, switchScope);
                    if (actual == TypeId::Invalid || (!numeric && !string))
                    {
                        continue;
                    }
                    opt<ConstantValue> constant = evalConstantValue(value.get(), sourceUnitId, switchScope);
                    if (constant && numeric)
                    {
                        constant = implicitPrimitiveConvert(*constant, *numeric);
                    }
                    if (!constant || (string && !std::holds_alternative<ustr>(*constant)))
                    {
                        noticeError(SemanticErrorKind::InvalidCaseLabel, sourceUnitId, value->range, {},
                                    {selector});
                    } else if (jcutils::contains(seenValues, *constant))
                    {
                        noticeError(SemanticErrorKind::DuplicateCaseLabel, sourceUnitId, value->range);
                    } else
                    {
                        result.expressions[value.get()].constantValue = constant;
                        seenValues.push_back(std::move(*constant));
                    }
                }
            }
            if (!branch.ruleStatement && !branch.ruleExpr)
            {
                lastGroupCompletes = true;
                for (const uptr<ast::Statement>& child : branch.statements)
                {
                    if (lastGroupCompletes == false)
                    {
                        noticeError(SemanticErrorKind::UnreachableStatement, sourceUnitId, child->range);
                        break;
                    }
                    analyzeStatement(child.get(), sourceUnitId, switchScope);
                    lastGroupCompletes = completesNormally(*child);
                }
            }
            else if (branch.ruleStatement)
            {
                lastGroupCompletes = false;
                analyzeStatement(branch.ruleStatement.get(), sourceUnitId, switchScope);
                const opt<bool> rule = completesNormally(*branch.ruleStatement);
                if (expression && rule == true)
                    noticeError(SemanticErrorKind::InvalidOperand, sourceUnitId, branch.range, {}, {}, std::nullopt, u"switch rule missing yield");
                arrowRuleCompletes |= rule.value_or(false);
                unknownArrowCompletion |= !rule.has_value();
            }
            else
            {
                lastGroupCompletes = false;
                if (expression)
                    analyzeYield(*branch.ruleExpr, sourceUnitId, switchScope);
                else
                    analyzeExpression(branch.ruleExpr.get(), sourceUnitId, switchScope);
                arrowRuleCompletes = true;
            }
        }
        if (totalPattern && sawDefault && std::ranges::any_of(covered, [&](TypeId type)
            { return canInvokeWith(selector, type, false); }))
            noticeError(SemanticErrorKind::DuplicateCaseLabel, sourceUnitId, node.range);
        if (enhanced && selector != TypeId::Invalid)
        {
            if (const auto* declared = std::get_if<DeclaredType>(&queryType(selector)))
            {
                auto permitted = queryAsTypeSymbol(declared->declaration).permittedSubtypes;
                const auto* external = std::get_if<ClassFileDeclaration>(&querySymbol(declared->declaration).origin);
                if (external && external->permittedBinaryNames)
                    for (const auto& name : *external->permittedBinaryNames)
                        permitted.push_back(resolveTypeSymbol(name, sourceUnitId));
                totalPattern |= !permitted.empty() && std::ranges::all_of(permitted, [&](SymbolId child)
                {
                    return child != SymbolId::Invalid && std::ranges::any_of(covered, [&](TypeId pattern)
                    {
                        const auto* parent = std::get_if<DeclaredType>(&queryType(pattern));
                        return parent && isSubtypeOf(child, parent->declaration);
                    });
                });
            }
            if (!expression && !sawDefault && !totalPattern && enumeration == SymbolId::Invalid)
                noticeError(SemanticErrorKind::InvalidOperand, sourceUnitId, node.range, {}, {}, std::nullopt, u"non-exhaustive switch");
            sawDefault |= totalPattern;
        }
        if (expression)
        {
            auto values = std::move(switchResults.back().values);
            switchResults.pop_back();
            const bool allConstants = enumeration != SymbolId::Invalid &&
                seenConstants.size() == queryAsTypeSymbol(enumeration).enumConstants.size();
            if ((!sawDefault && !allConstants) || values.empty() || lastGroupCompletes == true)
                noticeError(SemanticErrorKind::InvalidOperand, sourceUnitId, node.range, {}, {}, std::nullopt,
                    u"switch expression must be exhaustive and yield a value");
            if (values.empty() || std::ranges::find(values, TypeId::Invalid) != values.end())
                return TypeId::Invalid;
            if (expected != TypeId::Invalid)
                return expected;
            TypeId type = values.front();
            for (const auto other : values)
            {
                if (sameInvocationType(type, other))
                    continue;
                const auto left = conditionalPrimitive(type), right = conditionalPrimitive(other);
                if (left && right && *left != PrimitiveType::Boolean && *right != PrimitiveType::Boolean)
                    type = typePrimitive(std::max({*left, *right, PrimitiveType::Int}));
                else
                {
                    const auto box = [&](TypeId id)
                    {
                        if (const auto* primitive = std::get_if<PrimitiveType>(&queryType(id)))
                            return addType(DeclaredType{.declaration = resolveTypeSymbol(boxedPrimitiveName(*primitive), sourceUnitId)});
                        return id;
                    };
                    type = commonReferenceType(box(type), box(other));
                }
            }
            return type;
        }
        if (!sawDefault || arrowRuleCompletes || lastGroupCompletes == true || reachableBreaks.contains(switchStmt))
        {
            statementCompletion[switchStmt] = true;
        }
        else if (lastGroupCompletes == false && !unknownArrowCompletion)
        {
            statementCompletion[switchStmt] = false;
        }
        return TypeId::Invalid;
    }

    void SemanticAnalyzer::analyzeStatement(const ast::Statement* input, SourceUnitId sourceUnitId, ScopeId scopeId)
    {
        const auto expression = [&](const uptr<ast::Expr>& expr)
        {
            analyzeExpression(expr.get(), sourceUnitId, scopeId);
        };
        const auto statement = [&](const ast::Statement* stmt)
        {
            analyzeStatement(stmt, sourceUnitId, scopeId);
        };
        const auto nestedScope = [&](ScopeKind kind)
        {
            const ScopeId nested =
                addScope(ScopeRecord{
                    .kind = kind,
                    .parent = scopeId,
                    .owner = queryScope(scopeId).owner,
                    .jumpTarget = input});
            result.introducedScopes.emplace(input, nested);
            return nested;
        };
        if (const auto* block = dynamic_cast<const ast::BlockStatement*>(input))
        {
            const ScopeId blockScope = nestedScope(ScopeKind::Block);
            for (const auto& child : block->statements)
            {
                const auto* declaration = dynamic_cast<const ast::DeclStatement*>(child.get());
                if (const auto* alias = declaration
                        ? dynamic_cast<const ast::TypeAliasDecl*>(declaration->declaration.get()) : nullptr)
                    registerTypeAlias(*alias, sourceUnitId, blockScope);
            }
            bool reachable = true;
            bool skipping = false;
            for (const uptr<ast::Statement>& child : block->statements)
            {
                if (!reachable && !result.gotoTargets.empty())
                {
                    ast::visitPlainLabels(*child, [&](const ast::LabeledStatement& label)
                    {
                        if (std::ranges::any_of(result.gotoTargets, [&label](const auto& entry)
                        {
                            return entry.second.target == &label;
                        }))
                        {
                            skipping = false;
                            reachable = true;
                        }
                    });
                }
                if (!reachable && !skipping)
                {
                    noticeError(SemanticErrorKind::UnreachableStatement, sourceUnitId, child->range);
                    break;
                }
                analyzeStatement(child.get(), sourceUnitId, blockScope);
                reachable = completesNormally(*child).value_or(true);
                if (dynamic_cast<const ast::GotoStatement*>(child.get()))
                    skipping = true;
                if (!reachable && !skipping && child->range)
                {
                    const auto insideChild = [&](const ast::Statement& node)
                    {
                        return node.range && node.range->begin.offsetInFile >= child->range->begin.offsetInFile
                            && node.range->begin.offsetInFile < child->range->end.offsetInFile;
                    };
                    skipping = std::ranges::any_of(result.gotoTargets, [&](const auto& edge)
                    {
                        if (!insideChild(*edge.first) || insideChild(*edge.second.target))
                            return false;
                        for (auto scope = edge.second.sourceScope; scope != ScopeId::Invalid; scope = queryScope(scope).parent)
                        {
                            if (scope == blockScope)
                                return true;
                            const auto kind = queryScope(scope).kind;
                            if (kind == ScopeKind::Executable || kind == ScopeKind::Initializer
                                || kind == ScopeKind::Lambda || kind == ScopeKind::Type)
                                break;
                        }
                        return false;
                    });
                }
            }
        } else if (const auto* jump = dynamic_cast<const ast::GotoStatement*>(input))
        {
            for (auto scope = scopeId; scope != ScopeId::Invalid; scope = queryScope(scope).parent)
            {
                const auto& record = queryScope(scope);
                if (record.kind == ScopeKind::Executable || record.kind == ScopeKind::Initializer
                    || record.kind == ScopeKind::Lambda || record.kind == ScopeKind::Type)
                    break;
                const auto* block = dynamic_cast<const ast::BlockStatement*>(record.jumpTarget);
                if (record.kind != ScopeKind::Block || !block)
                    continue;
                const ast::LabeledStatement* target = nullptr;
                bool ambiguous = false;
                ast::visitPlainLabels(*block, [&](const ast::LabeledStatement& label)
                {
                    if (label.label == jump->label)
                    {
                        ambiguous |= target != nullptr;
                        target = &label;
                    }
                });
                if (!target)
                    continue;
                if (!ambiguous)
                {
                    result.gotoTargets.insert_or_assign(jump, GotoBinding{target, scopeId});
                    return;
                }
                break;
            }
            noticeError(SemanticErrorKind::InvalidGoto, sourceUnitId, input->range, {}, {}, std::nullopt, jump->label);
        } else if (const auto* decl = dynamic_cast<const ast::DeclStatement*>(input))
        {
            if (const auto* local = dynamic_cast<const ast::VariableDecl*>(decl->declaration.get()))
            {
                analyzeLocal(*local, sourceUnitId, scopeId);
            }
            else if (const auto* local = dynamic_cast<const ast::TypeDecl*>(decl->declaration.get()))
            {
                registerLocalType(*local, sourceUnitId, scopeId);
            }
            else if (const auto* alias = dynamic_cast<const ast::TypeAliasDecl*>(decl->declaration.get()))
            {
                if (!result.declarations.contains(alias))
                    registerTypeAlias(*alias, sourceUnitId, scopeId);
                resolveTypeAlias(result.declarations.at(alias));
            }
            else if (const auto* function = dynamic_cast<const ast::MethodDecl*>(decl->declaration.get()))
            {
                registerMethod(function, sourceUnitId, enclosingType(scopeId), scopeId);
                analyzeMethodBody(*function, sourceUnitId);
            }
        } else if (const auto* expr = dynamic_cast<const ast::ExprStatement*>(input))
        {
            expression(expr->expression);
            setPolymorphicReturn(result, expr->expression.get(), typeVoid());
        } else if (const auto* ret = dynamic_cast<const ast::ReturnStatement*>(input))
        {
            const SymbolId owner = queryScope(scopeId).owner;
            for (auto scope = scopeId; scope != ScopeId::Invalid && queryScope(scope).owner == owner;
                scope = queryScope(scope).parent)
            {
                if (queryScope(scope).kind == ScopeKind::Switch && !queryScope(scope).jumpTarget)
                {
                    noticeError(SemanticErrorKind::InvalidOperand, sourceUnitId, input->range, {}, {}, std::nullopt,
                        u"cannot return from a switch expression");
                    return;
                }
            }
            const ExecutableSymbol* method = nullptr;
            if (owner != SymbolId::Invalid)
            {
                method = std::get_if<ExecutableSymbol>(&querySymbol(owner).data);
            }
            TypeId expected;
            if (method && method->kind != ExecutableKind::Constructor)
            {
                expected = method->returnType;
            }
            else
            {
                expected = typeVoid();
            }

            TypeId actual;
            if (!ret->value)
            {
                actual = typeVoid();
            }
            else if (polyArgument(ret->value.get()) && expected != TypeId::Invalid)
            {
                actual = analyzeInitializer(ret->value.get(), expected, sourceUnitId, scopeId);
            }
            else
            {
                actual = analyzeExpression(ret->value.get(), sourceUnitId, scopeId, expected);
            }
            if (actual == TypeId::Invalid || expected == TypeId::Invalid)
            {
                return;
            }

            bool invalidReturn;
            if (ret->value)
            {
                invalidReturn = expected == typeVoid() || !canAssign(*ret->value, actual, expected, sourceUnitId, scopeId);
            }
            else
            {
                invalidReturn = expected != typeVoid();
            }
            if (invalidReturn)
            {
                noticeError(SemanticErrorKind::InvalidReturn, sourceUnitId, ret->value ? ret->value->range : ret->range,
                            {owner}, {actual, expected});
            }
        } else if (const auto* thrown = dynamic_cast<const ast::ThrowStatement*>(input))
        {
            const TypeId actual = analyzeExpression(thrown->value.get(), sourceUnitId, scopeId);
            if (actual != TypeId::Invalid)
            {
                const SymbolId throwable = resolveTypeSymbol(JAVA_LANG_THROWABLE, sourceUnitId);
                if (throwable != SymbolId::Invalid
                    && !canInvokeWith(actual, addType(DeclaredType{.declaration = throwable}), false))
                {
                    noticeError(SemanticErrorKind::InvalidThrownType, sourceUnitId, thrown->value->range, {}, {actual});
                }
                else
                {
                    const ast::Expr* value = ast::unparenthesizedExpr(thrown->value.get());
                    const auto binding = result.references.find(value);
                    const auto rethrow = binding == result.references.end() ? catchRethrows.end()
                        : catchRethrows.find(binding->second);
                    if (rethrow == catchRethrows.end() || rethrow->second.reassigned)
                    {
                        checkThrownException(actual, *thrown->value, sourceUnitId, scopeId);
                    }
                    else
                    {
                        const std::size_t errorsBefore = result.errors.size();
                        for (TypeId type : rethrow->second.types)
                        {
                            checkThrownException(type, *thrown->value, sourceUnitId, scopeId);
                        }
                        if (result.errors.size() == errorsBefore)
                        {
                            rethrow->second.sites.emplace_back(thrown->value.get(), scopeId);
                        }
                    }
                }
            }
        } else if (const auto* yield = dynamic_cast<const ast::YieldStatement*>(input))
        {
            analyzeYield(*yield->value, sourceUnitId, scopeId);
        } else if (const auto* branch = dynamic_cast<const ast::IfStatement*>(input))
        {
            analyzeCondition(branch->condition.get(), sourceUnitId, scopeId);
            analyzeStatement(branch->thenBranch.get(), sourceUnitId, patternScope(branch->condition.get(), true, scopeId));
            analyzeStatement(branch->elseBranch.get(), sourceUnitId, patternScope(branch->condition.get(), false, scopeId));
            if (branch->thenBranch && completesNormally(*branch->thenBranch) == false)
                patternScope(branch->condition.get(), false, scopeId, true);
            if (branch->elseBranch && completesNormally(*branch->elseBranch) == false)
                patternScope(branch->condition.get(), true, scopeId, true);
        } else if (const auto* loop = dynamic_cast<const ast::WhileStatement*>(input))
        {
            analyzeCondition(loop->condition.get(), sourceUnitId, scopeId);
            const opt<bool> condition = constantCondition(loop->condition.get());
            if (condition == false)
            {
                noticeError(SemanticErrorKind::UnreachableStatement, sourceUnitId, loop->body->range);
            }
            else
            {
                analyzeStatement(loop->body.get(), sourceUnitId,
                    patternScope(loop->condition.get(), true, nestedScope(ScopeKind::Loop)));
                if (!reachableBreaks.contains(loop))
                    patternScope(loop->condition.get(), false, scopeId, true);
            }
            statementCompletion[loop] = condition != true || reachableBreaks.contains(loop);
        } else if (const auto* loop = dynamic_cast<const ast::DoWhileStatement*>(input))
        {
            analyzeStatement(loop->body.get(), sourceUnitId, nestedScope(ScopeKind::Loop));
            analyzeCondition(loop->condition.get(), sourceUnitId, scopeId);
            if (reachableBreaks.contains(loop))
            {
                statementCompletion[loop] = true;
            }
            else if (constantCondition(loop->condition.get()) == true)
            {
                statementCompletion[loop] = false;
            }
            else if (reachableContinues.contains(loop))
            {
                statementCompletion[loop] = true;
            }
            else
            {
                statementCompletion[loop] = completesNormally(*loop->body);
            }
        } else if (const auto* loop = dynamic_cast<const ast::ForStatement*>(input))
        {
            const ScopeId loopScope = nestedScope(ScopeKind::For);
            if (loop->initializerDecl)
            {
                analyzeLocal(*loop->initializerDecl, sourceUnitId, loopScope);
            }

            for (const uptr<ast::Expr>& expr : loop->initializerExprs)
            {
                analyzeExpression(expr.get(), sourceUnitId, loopScope);
            }
            analyzeCondition(loop->condition.get(), sourceUnitId, loopScope);
            const opt<bool> condition = constantCondition(loop->condition.get());
            if (condition == false)
            {
                noticeError(SemanticErrorKind::UnreachableStatement, sourceUnitId, loop->body->range);
                statementCompletion[loop] = true;
                return;
            }
            for (const uptr<ast::Expr>& expr : loop->updateExprs)
            {
                analyzeExpression(expr.get(), sourceUnitId, loopScope);
            }
            analyzeStatement(loop->body.get(), sourceUnitId, patternScope(loop->condition.get(), true, loopScope));
            statementCompletion[loop] = (loop->condition && condition != true) || reachableBreaks.contains(loop);
        } else if (const auto* loop = dynamic_cast<const ast::EnhancedForStatement*>(input))
        {
            const TypeId iterable = analyzeExpression(loop->iterableExpr.get(), sourceUnitId, scopeId);
            const TypeId element = enhancedForElement(*loop, iterable, sourceUnitId);
            if (iterable != TypeId::Invalid && element == TypeId::Invalid)
            {
                noticeError(SemanticErrorKind::InvalidOperand, sourceUnitId, loop->iterableExpr->range,
                            {}, {iterable}, std::nullopt, u"enhanced for");
            }

            const ScopeId loopScope = nestedScope(ScopeKind::For);
            analyzeLocal(loop->variableDecl, sourceUnitId, loopScope);
            for (const ast::VariableDeclarator& declarator : loop->variableDecl.declarators)
            {
                auto& variable = queryAsVariableSymbol(result.declarations.at(&declarator));
                if (loop->variableDecl.type.objectType == ast::ObjectType::Inferred)
                    variable.type = element;
                const TypeId target = variable.type;
                if (element != TypeId::Invalid && target != TypeId::Invalid && !canInvokeWith(element, target, true))
                {
                    noticeError(SemanticErrorKind::TypeMismatch, sourceUnitId, declarator.range, {}, {element, target});
                }
            }
            analyzeStatement(loop->body.get(), sourceUnitId, loopScope);
        } else if (const auto* labeled = dynamic_cast<const ast::LabeledStatement*>(input))
        {
            const ScopeId labelScope = nestedScope(ScopeKind::LabeledStatement);
            ScopeRecord& scope = queryScope(labelScope);
            addDeclaration(scope.labels, *labeled, SymbolRecord{
                .name = labeled->label,
                .owner = scope.owner,
                .origin = SourceDeclaration{.unit = sourceUnitId, .node = labeled},
                .data = LabelSymbol{}
            });
            analyzeStatement(labeled->statement.get(), sourceUnitId, labelScope);
            if (reachableBreaks.contains(labeled))
            {
                statementCompletion[labeled] = true;
            }
            else
            {
                statementCompletion[labeled] = completesNormally(*labeled->statement);
            }
        } else if (const auto* breakStmt = dynamic_cast<const ast::BreakStatement*>(input);
            breakStmt || dynamic_cast<const ast::ContinueStatement*>(input))
        {
            const opt<ustr>& label = breakStmt
                                         ? breakStmt->label
                                         : dynamic_cast<const ast::ContinueStatement*>(input)->label;
            bool reachesTarget = true;
            for (ScopeId current = scopeId; current != ScopeId::Invalid; current = queryScope(current).parent)
            {
                const ScopeRecord& scope = queryScope(current);
                if (scope.kind == ScopeKind::Switch && !scope.jumpTarget)
                {
                    noticeError(SemanticErrorKind::InvalidOperand, sourceUnitId, input->range, {}, {}, std::nullopt,
                        u"cannot jump out of a switch expression");
                    return;
                }
                reachesTarget &= !scope.suppressesExceptions;
                if (!label && (scope.kind == ScopeKind::For || scope.kind == ScopeKind::Loop
                    || (breakStmt && scope.kind == ScopeKind::Switch)))
                {
                    if (reachesTarget && scope.jumpTarget)
                    {
                        (breakStmt ? reachableBreaks : reachableContinues).insert(scope.jumpTarget);
                    }
                    return;
                }
                if (label && scope.kind == ScopeKind::LabeledStatement)
                {
                    const auto match = scope.labels.find(*label);
                    if (match != scope.labels.end())
                    {
                        const SymbolId id = match->second.front().symbol;
                        const auto& origin = std::get<SourceDeclaration>(querySymbol(id).origin);
                        const auto& target = dynamic_cast<const ast::LabeledStatement&>(*origin.node);
                        const ast::Statement* body = target.statement.get();
                        if (breakStmt || dynamic_cast<const ast::WhileStatement*>(body)
                            || dynamic_cast<const ast::DoWhileStatement*>(body) || dynamic_cast<const ast::ForStatement
                                *>(body)
                            || dynamic_cast<const ast::EnhancedForStatement*>(body))
                        {
                            result.references.emplace(input, id);
                            if (reachesTarget)
                            {
                                if (breakStmt)
                                {
                                    reachableBreaks.insert(&target);
                                }
                                else
                                {
                                    reachableContinues.insert(body);
                                }
                            }
                            return;
                        }
                        break;
                    }
                }
                if (scope.kind == ScopeKind::Executable || scope.kind == ScopeKind::Initializer
                    || scope.kind == ScopeKind::Lambda || scope.kind == ScopeKind::Type)
                {
                    break;
                }
            }
            ustr_view target = breakStmt ? u"break" : u"continue";
            if (label)
            {
                target = *label;
            }
            noticeError(SemanticErrorKind::InvalidJump, sourceUnitId, input->range, {}, {}, std::nullopt, target);
        } else if (const auto* attempt = dynamic_cast<const ast::TryStatement*>(input))
        {
            analyzeTryStatement(*attempt, sourceUnitId, scopeId);
        } else if (const auto* switchStmt = dynamic_cast<const ast::SwitchStatement*>(input))
        {
            analyzeSwitch(switchStmt, nullptr, TypeId::Invalid, sourceUnitId, scopeId);
        } else if (const auto* assertion = dynamic_cast<const ast::AssertStatement*>(input))
        {
            for (ustr_view name : {JAVA_LANG_CLASS, JAVA_LANG_ASSERTION_ERROR})
            {
                const SymbolId runtimeType = resolveTypeSymbol(name, sourceUnitId);
                if (runtimeType != SymbolId::Invalid)
                    loadExternalMembers(runtimeType);
            }
            analyzeCondition(assertion->condition.get(), sourceUnitId, scopeId);
            if (assertion->message && analyzeExpression(assertion->message.get(), sourceUnitId, scopeId) == typeVoid())
            {
                noticeError(SemanticErrorKind::InvalidOperand, sourceUnitId, assertion->message->range,
                            {}, {typeVoid()}, std::nullopt, u"assert detail");
            }
        } else if (const auto* monitor = dynamic_cast<const ast::SynchronizedStatement*>(input))
        {
            const TypeId lock = analyzeExpression(monitor->monitorExpr.get(), sourceUnitId, scopeId);
            if (lock != TypeId::Invalid && (std::holds_alternative<SpecialType>(queryType(lock))
                || std::holds_alternative<PrimitiveType>(queryType(lock))))
            {
                noticeError(SemanticErrorKind::InvalidOperand, sourceUnitId, monitor->monitorExpr->range,
                            {}, {lock}, std::nullopt, u"synchronized");
            }
            statement(monitor->body.get());
        } else if (const auto* call = dynamic_cast<const ast::ConstructorCallStatement*>(input))
        {
            const SymbolId executable = queryScope(scopeId).owner;
            if (executable != SymbolId::Invalid)
            {
                const SymbolRecord& symbol = querySymbol(executable);
                if (const ExecutableSymbol* method = std::get_if<ExecutableSymbol>(&symbol.data);
                    method && method->kind == ExecutableKind::Constructor)
                {
                    const auto& source = std::get<SourceDeclaration>(symbol.origin);
                    const auto& constructor = static_cast<const ast::ConstructorDecl&>(*source.node);
                    const auto* allowed = explicitConstructorCall(constructor);
                    if (allowed != call)
                    {
                        noticeError(allowed ? SemanticErrorKind::DuplicateConstructorInvocation
                                            : SemanticErrorKind::MisplacedConstructorInvocation,
                                    sourceUnitId, call->range);
                        return;
                    }
                    if (call->isSuper && queryAsTypeSymbol(symbol.owner).kind == TypeDeclarationKind::Enum)
                    {
                        noticeError(SemanticErrorKind::MisplacedConstructorInvocation, sourceUnitId, call->range);
                        return;
                    }
                    TypeId target;
                    if (call->isSuper)
                    {
                        target = queryAsTypeSymbol(symbol.owner).superclass;
                    }
                    else
                    {
                        target = addType(DeclaredType{.declaration = symbol.owner});
                    }

                    const ScopeId arguments = addScope(ScopeRecord{
                        .kind = ScopeKind::ConstructorArguments, .parent = scopeId, .owner = executable
                    });
                    analyzeExpression(call->qualifier.get(), sourceUnitId, arguments);
                    resolveConstructor(*call, target, call->typeArguments, call->arguments, sourceUnitId, arguments,
                        call->isSuper);
                }
            }
        }
    }

    bool SemanticAnalyzer::usesDiamond(const ast::NewExpr& expression)
    {
        return !expression.type.nameParts.empty() && expression.type.nameParts.back().diamond;
    }

    TypeId SemanticAnalyzer::analyzeCreation(const ast::NewExpr& expression, SourceUnitId sourceUnitId, ScopeId scopeId,
                                             TypeId expected, InvocationProbe* probe)
    {
        const TypeId qualifier = analyzeExpression(expression.qualifier.get(), sourceUnitId, scopeId);
        if (expression.qualifier && qualifier == TypeId::Invalid)
        {
            return TypeId::Invalid;
        }
        TypeId type = resolveType(expression.type, sourceUnitId, scopeId, !probe, qualifier);
        if (type != TypeId::Invalid)
        {
            const DeclaredType* declared = std::get_if<DeclaredType>(&queryType(type));
            if (declared)
            {
                if (std::ranges::any_of(declared->arguments, [&](const TypeId argument)
                {
                    return std::holds_alternative<WildcardType>(queryType(argument));
                }))
                {
                    noticeError(SemanticErrorKind::InvalidTypeArgument, sourceUnitId, expression.type.range,
                                {declared->declaration});
                    return TypeId::Invalid;
                }
                const TypeSymbol& symbol = queryAsTypeSymbol(declared->declaration);
                const SymbolRecord& classSymbol = querySymbol(declared->declaration);
                const bool innerMember = requiresEnclosingInstance(declared->declaration);
                if (expression.qualifier && !innerMember)
                {
                    noticeError(SemanticErrorKind::InvalidEnclosingQualifier, sourceUnitId, expression.type.range, {}, {type});
                    return TypeId::Invalid;
                }
                if (!expression.qualifier && innerMember && !hasEnclosingInstance(classSymbol.owner, scopeId))
                {
                    noticeError(SemanticErrorKind::MissingEnclosingInstance, sourceUnitId, expression.type.range,
                                {classSymbol.owner}, {type});
                    return TypeId::Invalid;
                }
                const bool interface = symbol.kind == TypeDeclarationKind::Interface || symbol.kind ==
                    TypeDeclarationKind::Annotation;
                const bool abstract = jcutils::contains(querySymbol(declared->declaration).modifiers,
                                                        FlagType::Abstract);
                const bool isFinal = jcutils::contains(querySymbol(declared->declaration).modifiers,
                                                       FlagType::Final);
                if (symbol.kind == TypeDeclarationKind::Enum || (!expression.members && (abstract || interface))
                    || (expression.members && (isFinal || symbol.kind == TypeDeclarationKind::Record
                        || symbol.kind == TypeDeclarationKind::Annotation || (interface && !expression.arguments.empty()))))
                {
                    noticeError(SemanticErrorKind::InvalidInstantiation, sourceUnitId, expression.type.range, {},
                                {type});
                    return TypeId::Invalid;
                }
                const bool diamond = usesDiamond(expression);
                if (diamond && (symbol.typeParameters.empty() || !expression.typeArguments.empty()))
                {
                    noticeError(SemanticErrorKind::InvalidTypeArgument, sourceUnitId, expression.type.range,
                                {declared->declaration});
                    return TypeId::Invalid;
                }
                if (!interface)
                {
                    type = resolveConstructor(expression, type, expression.typeArguments, expression.arguments,
                                              sourceUnitId, scopeId, expression.members.has_value(), expected, diamond, probe);
                    if (type == TypeId::Invalid)
                    {
                        return TypeId::Invalid;
                    }
                }
                else if (diamond)
                {
                    type = inferDiamondInterface(type, expected);
                    if (type == TypeId::Invalid)
                    {
                        noticeError(SemanticErrorKind::InvalidTypeArgument, sourceUnitId, expression.type.range,
                                    {declared->declaration});
                        return type;
                    }
                }
                if (expression.members && !probe)
                {
                    return analyzeAnonymousClass(expression, type, sourceUnitId, scopeId);
                }
            }
        }
        return type;
    }

    TypeId SemanticAnalyzer::resolveExpressionType(const ast::Expr& input, SourceUnitId sourceUnitId, ScopeId scopeId,
                                                   TypeId expected, bool assignmentTarget)
    {
        if (dynamic_cast<const ast::ArrayInitializerExpr*>(&input))
            return analyzeInitializer(&input, expected, sourceUnitId, scopeId);
        const auto operandType = [&](TypeId id) -> opt<PrimitiveType>
        {
            const TypeRecord& record = queryType(id);
            if (const PrimitiveType* primitive = std::get_if<PrimitiveType>(&record))
            {
                return *primitive;
            }
            if (const DeclaredType* type = std::get_if<DeclaredType>(&record))
            {
                return unboxedPrimitiveType(queryAsTypeSymbol(type->declaration).canonicalName);
            }
            return std::nullopt;
        };
        const auto integral = [](opt<PrimitiveType> type)
        {
            return type == PrimitiveType::Byte || type == PrimitiveType::Short || type == PrimitiveType::Char
                || type == PrimitiveType::Int || type == PrimitiveType::Long;
        };
        const auto invalidOperand = [&](ustr_view operation, const std::vector<TypeId>& types)
        {
            noticeError(SemanticErrorKind::InvalidOperand, sourceUnitId, input.range, {}, types, std::nullopt,
                        operation);
            return TypeId::Invalid;
        };
        const auto checkWriteTarget = [&](const ast::Expr& operand)
        {
            const ast::Expr* target = ast::unparenthesizedExpr(&operand);
            const auto binding = result.references.find(target);
            if (binding == result.references.end())
            {
                if (const auto* member = dynamic_cast<const ast::MemberAccessExpr*>(target);
                    member && member->name == u"length")
                {
                    const auto receiver = result.expressions.find(member->receiver.get());
                    if (receiver != result.expressions.end() && receiver->second.type != TypeId::Invalid
                        && std::holds_alternative<ArrayType>(queryType(receiver->second.type)))
                    {
                        noticeError(SemanticErrorKind::AssignmentToFinal, sourceUnitId, operand.range, {}, {},
                                    std::nullopt, member->name);
                    }
                }
                return;
            }
            const SymbolRecord& symbol = querySymbol(binding->second);
            if (auto rethrow = catchRethrows.find(binding->second); rethrow != catchRethrows.end())
            {
                rethrow->second.reassigned = true;
            }
            if (!jcutils::contains(symbol.modifiers, FlagType::Final))
            {
                return;
            }
            const SourceDeclaration* origin = std::get_if<SourceDeclaration>(&symbol.origin);
            const auto* declarator = origin ? dynamic_cast<const ast::VariableDeclarator*>(origin->node) : nullptr;
            bool writable = declarator && !declarator->initializer;
            if (writable && std::get<VariableSymbol>(symbol.data).kind == VariableKind::Field)
            {
                const auto* member = dynamic_cast<const ast::MemberAccessExpr*>(target);
                const ast::ThisExpr* receiver = nullptr;
                if (member)
                {
                    receiver = dynamic_cast<const ast::ThisExpr*>(ast::unparenthesizedExpr(member->receiver.get()));
                }
                const bool isStatic = jcutils::contains(symbol.modifiers, FlagType::Static);
                writable = false;
                if (!member || (!isStatic && receiver && receiver->qualifier.empty()))
                {
                    for (ScopeId current = scopeId; current != ScopeId::Invalid; current = queryScope(current).parent)
                    {
                        const ScopeRecord& scope = queryScope(current);
                        if (scope.kind == ScopeKind::Lambda || scope.kind == ScopeKind::Type)
                        {
                            break;
                        }
                        if (scope.kind == ScopeKind::Executable)
                        {
                            writable = !isStatic && querySymbol(scope.owner).owner == symbol.owner
                                && queryAsExecutableSymbol(scope.owner).kind == ExecutableKind::Constructor;
                            break;
                        }
                        if (scope.kind == ScopeKind::Initializer)
                        {
                            writable = isStatic == scope.staticContext
                                && (scope.owner == symbol.owner || querySymbol(scope.owner).owner == symbol.owner);
                            break;
                        }
                    }
                }
            }
            if (!writable)
            {
                noticeError(SemanticErrorKind::AssignmentToFinal, sourceUnitId, operand.range, {binding->second});
            }
        };
        if (const auto entry = result.expressions.find(&input);
            !probingLambdaBody && entry != result.expressions.end() && entry->second.type != TypeId::Invalid)
        {
            return entry->second.type;
        }
        if (const auto* literal = dynamic_cast<const ast::ClassLiteralExpr*>(&input))
        {
            TypeId type = resolveType(literal->type, sourceUnitId, scopeId);
            if (type == TypeId::Invalid)
                return type;
            TypeId component = type;
            while (const auto* array = std::get_if<ArrayType>(&queryType(component)))
                component = array->component;
            const auto* declared = std::get_if<DeclaredType>(&queryType(component));
            for (const auto* part = declared; part; part = part->enclosingType == TypeId::Invalid
                    ? nullptr : std::get_if<DeclaredType>(&queryType(part->enclosingType)))
            {
                if (!part->arguments.empty())
                {
                    noticeError(SemanticErrorKind::InvalidClassLiteral, sourceUnitId, input.range, {}, {type});
                    return TypeId::Invalid;
                }
            }
            if (std::holds_alternative<TypeVariable>(queryType(component)))
            {
                noticeError(SemanticErrorKind::InvalidClassLiteral, sourceUnitId, input.range, {}, {type});
                return TypeId::Invalid;
            }
            ustr_view boxed;
            if (const auto* primitive = std::get_if<PrimitiveType>(&queryType(type)))
                boxed = boxedPrimitiveName(*primitive);
            else if (type == typeVoid())
                boxed = u"java.lang.Void";
            if (!boxed.empty())
            {
                const SymbolId wrapper = resolveTypeSymbol(boxed, sourceUnitId);
                if (wrapper == SymbolId::Invalid)
                    return TypeId::Invalid;
                type = addType(DeclaredType{.declaration = wrapper});
            }
            const SymbolId classType = resolveTypeSymbol(JAVA_LANG_CLASS, sourceUnitId);
            return classType == SymbolId::Invalid ? TypeId::Invalid
                : addType(DeclaredType{.declaration = classType, .arguments = {type}});
        }
        if (const auto* expr = dynamic_cast<const ast::CallExpr*>(&input))
        {
            const SymbolId method = resolveMethod(*expr, sourceUnitId, scopeId, expected);
            if (method == SymbolId::Invalid)
                return TypeId::Invalid;
            auto& invocation = result.invocations.at(expr);
            if (!probingLambdaBody && queryAsExecutableSymbol(method).isVarargs && signaturePolymorphic(result, method))
            {
                // JLS 15.12.3: the JVM descriptor uses the actual argument types.
                // Keep the declaration intact for other calls to the same handle.
                const auto target = addSymbol(querySymbol(method));
                auto& executable = queryAsExecutableSymbol(target);
                executable.isVarargs = false;
                executable.parameters.clear();
                invocation.usesVariableArity = false;
                invocation.signature.parameterTypes.clear();
                for (const auto& argument : expr->arguments)
                {
                    const auto* info = result.findExpression(*argument);
                    if (!info || info->type == TypeId::Invalid)
                        return TypeId::Invalid;
                    auto type = eraseType(info->type);
                    if (const auto* special = std::get_if<SpecialType>(&queryType(type)); special && *special == SpecialType::Null)
                        type = addType(DeclaredType{.declaration = resolveTypeSymbol(u"java.lang.Void", sourceUnitId)});
                    invocation.signature.parameterTypes.push_back(type);
                    executable.parameters.push_back(addSymbol(SymbolRecord{
                        .owner = target, .data = VariableSymbol{.kind = VariableKind::Parameter, .type = type}
                    }));
                }
                invocation.target = target;
                result.references.insert_or_assign(expr->callee.get(), target);
            }
            return invocation.signature.returnType;
        }
        if (const auto* expr = dynamic_cast<const ast::NameExpr*>(&input))
        {
            TypeId fieldType = TypeId::Invalid;
            const SymbolId variable = resolveName(*expr, sourceUnitId, scopeId, true, assignmentTarget, &fieldType);
            if (variable != SymbolId::Invalid)
            {
                result.references.insert_or_assign(&input, variable);
            }

            if (fieldType != TypeId::Invalid)
                return fieldType;
            return variable == SymbolId::Invalid ? TypeId::Invalid : queryAsVariableSymbol(variable).type;
        }
        if (const auto* expr = dynamic_cast<const ast::MemberAccessExpr*>(&input))
        {
            const SymbolId field = resolveMember(*expr, sourceUnitId, scopeId);
            if (field != SymbolId::Invalid)
            {
                result.references.insert_or_assign(&input, field);
            }
            if (const auto expression = result.expressions.find(&input); expression != result.expressions.end())
            {
                return expression->second.type;
            }
            return TypeId::Invalid;
        }
        if (const auto* expr = dynamic_cast<const ast::ParenExpr*>(&input))
        {
            return analyzeExpression(expr->expression.get(), sourceUnitId, scopeId, expected, assignmentTarget);
        }
        if (const auto* expr = dynamic_cast<const ast::CastExpr*>(&input))
        {
            TypeId target = resolveType(expr->castType, sourceUnitId, scopeId);
            if (!expr->additionalBounds.empty() && target != TypeId::Invalid)
            {
                IntersectionType intersection{.bounds = {target}};
                std::unordered_set<SymbolId> distinct;
                if (const auto* first = std::get_if<DeclaredType>(&queryType(target)))
                {
                    distinct.insert(first->declaration);
                }
                for (const ast::TypeNode& bound : expr->additionalBounds)
                {
                    const TypeId id = resolveType(bound, sourceUnitId, scopeId);
                    if (id == TypeId::Invalid)
                    {
                        return TypeId::Invalid;
                    }
                    const auto* declared = std::get_if<DeclaredType>(&queryType(id));
                    if (!declared || queryAsTypeSymbol(declared->declaration).kind != TypeDeclarationKind::Interface
                        || !distinct.insert(declared->declaration).second)
                    {
                        noticeError(SemanticErrorKind::InvalidIntersectionBound, sourceUnitId, bound.range, {}, {id});
                        return TypeId::Invalid;
                    }
                    intersection.bounds.push_back(id);
                }
                target = addType(smove(intersection));
            }
            TypeId actual;
            if (polyArgument(expr->value.get()) && target != TypeId::Invalid)
            {
                actual = analyzeInitializer(expr->value.get(), target, sourceUnitId, scopeId);
            }
            else
            {
                actual = analyzeExpression(expr->value.get(), sourceUnitId, scopeId);
            }
            if (actual == TypeId::Invalid || target == TypeId::Invalid)
            {
                return target;
            }
            if (setPolymorphicReturn(result, expr->value.get(), target))
                return target;

            const auto* primitive = std::get_if<PrimitiveType>(&queryType(target));
            const auto* source = std::get_if<PrimitiveType>(&queryType(actual));
            bool permitted = false;
            if (source && primitive)
            {
                permitted = (*source == PrimitiveType::Boolean) == (*primitive == PrimitiveType::Boolean);
            }
            else if (source)
            {
                permitted = canInvokeWith(actual, target, true);
            }
            else if (primitive)
            {
                permitted = canInvokeWith(actual, target, true);
                if (!permitted && !operandType(actual) && !std::holds_alternative<SpecialType>(queryType(actual)))
                {
                    const SymbolId boxed = resolveTypeSymbol(boxedPrimitiveName(*primitive), sourceUnitId);
                    if (boxed != SymbolId::Invalid)
                    {
                        permitted = canCastReference(actual, addType(DeclaredType{.declaration = boxed}));
                    }
                }
            }
            else
            {
                permitted = canCastReference(actual, target);
            }
            if (!permitted)
            {
                noticeError(SemanticErrorKind::InvalidCast, sourceUnitId, expr->range, {}, {actual, target});
                return TypeId::Invalid;
            }
            return target;
        }
        if (const ast::NewExpr* expr = dynamic_cast<const ast::NewExpr*>(&input))
        {
            return analyzeCreation(*expr, sourceUnitId, scopeId, expected);
        }
        if (const auto* expr = dynamic_cast<const ast::ArrayAccessExpr*>(&input))
        {
            const TypeId index = analyzeExpression(expr->indexExpr.get(), sourceUnitId, scopeId);
            const TypeId array = analyzeExpression(expr->arrayExpr.get(), sourceUnitId, scopeId);
            if (index != TypeId::Invalid && !canInvokeWith(index, typeInt(), true))
            {
                return invalidOperand(u"array index", {index});
            }
            if (array != TypeId::Invalid)
            {
                if (const ArrayType* type = std::get_if<ArrayType>(&queryType(array)))
                {
                    return type->component;
                }
                return invalidOperand(u"array access", {array});
            }

            return TypeId::Invalid;
        }
        if (const auto* expr = dynamic_cast<const ast::NewArrayExpr*>(&input))
        {
            TypeId type = resolveType(expr->elementType, sourceUnitId, scopeId);
            for (const ast::ArrayDimensionExpr& dimension : expr->dimensions)
            {
                checkAnnotations(dimension.annotations, sourceUnitId, scopeId, {u"TYPE_USE"});
                const TypeId size = analyzeExpression(dimension.sizeExpr.get(), sourceUnitId, scopeId);
                if (size != TypeId::Invalid && !canInvokeWith(size, typeInt(), true))
                {
                    noticeError(SemanticErrorKind::InvalidOperand, sourceUnitId, dimension.range, {}, {size},
                                std::nullopt, u"array dimension");
                }
                if (type != TypeId::Invalid)
                {
                    type = addType(ArrayType{.component = type});
                }
            }
            analyzeInitializer(expr->initializer.get(), type, sourceUnitId, scopeId);
            return type;
        }
        if (const auto* expr = dynamic_cast<const ast::InstanceOfExpr*>(&input))
        {
            const TypeId actual = analyzeExpression(expr->value.get(), sourceUnitId, scopeId);
            if (expr->pattern)
            {
                const auto local = addScope(ScopeRecord{.kind = ScopeKind::Block, .parent = scopeId,
                    .owner = queryScope(scopeId).owner});
                analyzePattern(*expr->pattern, actual, sourceUnitId, local);
                if (const auto* binding = dynamic_cast<const ast::TypePattern*>(expr->pattern.get());
                    binding && actual != TypeId::Invalid && result.writtenTypes.contains(&binding->type))
                {
                    const auto target = result.writtenTypes.at(&binding->type);
                    if (target != TypeId::Invalid && canInvokeWith(actual, target, false))
                        noticeError(SemanticErrorKind::InvalidOperand, sourceUnitId, input.range,
                            {}, {actual, target}, std::nullopt, u"unconditional instanceof pattern");
                }
            }
            if (expr->testType)
            {
                const TypeId target = resolveType(*expr->testType, sourceUnitId, scopeId);
                if (actual != TypeId::Invalid && target != TypeId::Invalid
                    && (!isReifiable(target) || !canCastReference(actual, target)))
                {
                    noticeError(SemanticErrorKind::InvalidOperand, sourceUnitId, expr->range,
                                {}, {actual, target}, std::nullopt, u"instanceof");
                }
            }
            return typeBoolean();
        }
        if (const auto* expr = dynamic_cast<const ast::BinaryExpr*>(&input))
        {
            const auto* assignment = dynamic_cast<const ast::AssignExpr*>(expr);
            const bool simpleAssignment = assignment && assignment->op == ast::AssignOp::Assign;
            const TypeId left = analyzeExpression(expr->left.get(), sourceUnitId, scopeId, TypeId::Invalid,
                                                  simpleAssignment);
            TypeId right;
            if (simpleAssignment && polyArgument(expr->right.get()) && left != TypeId::Invalid)
            {
                right = analyzeInitializer(expr->right.get(), left, sourceUnitId, scopeId);
            }
            else
            {
                const TypeId target = simpleAssignment ? left : TypeId::Invalid;
                const auto* logical = dynamic_cast<const ast::LogicalExpr*>(expr);
                const auto rightScope = logical ? patternScope(expr->left.get(), logical->op == ast::LogicalOp::And, scopeId) : scopeId;
                right = analyzeExpression(expr->right.get(), sourceUnitId, rightScope, target);
            }
            if (left == TypeId::Invalid || right == TypeId::Invalid)
            {
                return TypeId::Invalid;
            }
            if (assignment)
            {
                checkWriteTarget(*assignment->left);
                if (assignment->op == ast::AssignOp::Assign)
                {
                    if (!canAssign(*assignment->right, right, left, sourceUnitId, scopeId))
                    {
                        noticeError(SemanticErrorKind::TypeMismatch, sourceUnitId, assignment->right->range, {},
                                    {right, left});
                    }
                    return left;
                }

                const opt<PrimitiveType> a = operandType(left);
                const opt<PrimitiveType> b = operandType(right);
                bool valid = a && b && a != PrimitiveType::Boolean && b != PrimitiveType::Boolean;
                using enum ast::AssignOp;
                switch (assignment->op)
                {
                    case PlusAssign:
                        valid |= isType(left, JAVA_LANG_STRING) && right != typeVoid();
                        break;
                    case AmpersandAssign:
                    case PipeAssign:
                    case CaretAssign:
                        valid = (integral(a) && integral(b))
                            || (a == PrimitiveType::Boolean && b == PrimitiveType::Boolean);
                        break;
                    case LeftShiftAssign:
                    case RightShiftAssign:
                    case UnsignedRightShiftAssign:
                        valid = integral(a) && integral(b);
                        break;
                    default:
                        break;
                }
                if (!valid)
                {
                    return invalidOperand(u"compound assignment", {left, right});
                }
                return left;
            }

            const opt<PrimitiveType> a = operandType(left);
            const opt<PrimitiveType> b = operandType(right);
            const bool bothNumeric = a && b && *a != PrimitiveType::Boolean && *b != PrimitiveType::Boolean;
            const bool bothBoolean = a == PrimitiveType::Boolean && b == PrimitiveType::Boolean;
            if (const auto* logical = dynamic_cast<const ast::LogicalExpr*>(expr))
            {
                if (bothBoolean)
                {
                    return typeBoolean();
                }
                return invalidOperand(logical->op == ast::LogicalOp::And ? u"&&" : u"||", {left, right});
            }
            if (const auto* compare = dynamic_cast<const ast::CompareExpr*>(expr))
            {
                const bool equality = compare->op == ast::CompareOp::Equal || compare->op == ast::CompareOp::NotEqual;
                const bool references = !std::holds_alternative<PrimitiveType>(queryType(left))
                    && !std::holds_alternative<PrimitiveType>(queryType(right));
                if (bothNumeric || (equality && (bothBoolean || (references && canCastReference(left, right)))))
                {
                    return typeBoolean();
                }
                constexpr ustr_view operators[] = {u"==", u"!=", u"<", u"<=", u">", u">="};
                return invalidOperand(operators[static_cast<std::size_t>(compare->op)], {left, right});
            }
            if (const auto* bitwise = dynamic_cast<const ast::BitwiseExpr*>(expr))
            {
                if (bothBoolean)
                    return typeBoolean();
                if (!integral(a) || !integral(b))
                {
                    constexpr ustr_view operators[] = {u"&", u"|", u"^"};
                    return invalidOperand(operators[static_cast<std::size_t>(bitwise->op)], {left, right});
                }
            }
            if (const auto* shift = dynamic_cast<const ast::ShiftExpr*>(expr))
            {
                if (!integral(a) || !integral(b))
                {
                    constexpr ustr_view operators[] = {u"<<", u">>", u">>>"};
                    return invalidOperand(operators[static_cast<std::size_t>(shift->op)], {left, right});
                }
                return *a == PrimitiveType::Long ? typeLong() : typeInt();
            }
            if (const auto* arithmetic = dynamic_cast<const ast::ArithmeticExpr*>(expr))
            {
                if (arithmetic->op == ast::ArithmeticOp::Add && (isType(left, JAVA_LANG_STRING) || isType(
                        right, JAVA_LANG_STRING))
                    && left != typeVoid() && right != typeVoid())
                {
                    return isType(left, JAVA_LANG_STRING) ? left : right;
                }
                if (!bothNumeric)
                {
                    constexpr ustr_view operators[] = {u"+", u"-", u"*", u"/", u"%"};
                    return invalidOperand(operators[static_cast<std::size_t>(arithmetic->op)], {left, right});
                }
            }

            return bothNumeric ? typePrimitive(std::max({*a, *b, PrimitiveType::Int})) : TypeId::Invalid;
        }
        if (const auto* expr = dynamic_cast<const ast::UnaryExpr*>(&input))
        {
            const TypeId operand = analyzeExpression(expr->operand.get(), sourceUnitId, scopeId);
            if (operand == TypeId::Invalid)
            {
                return TypeId::Invalid;
            }
            const opt<PrimitiveType> type = operandType(operand);
            if (expr->op == ast::UnaryOp::Not)
            {
                return type == PrimitiveType::Boolean ? typeBoolean() : invalidOperand(u"!", {operand});
            }
            if (!type || type == PrimitiveType::Boolean || (expr->op == ast::UnaryOp::Complement && !integral(type)))
            {
                constexpr ustr_view operators[] = {u"+", u"-", u"!", u"~"};
                return invalidOperand(operators[static_cast<std::size_t>(expr->op)], {operand});
            }

            return typePrimitive(std::max(*type, PrimitiveType::Int));
        }
        if (const auto* expr = dynamic_cast<const ast::IncDecExpr*>(&input))
        {
            const TypeId type = analyzeExpression(expr->operand.get(), sourceUnitId, scopeId);
            if (type != TypeId::Invalid)
            {
                const ast::Expr* target = ast::unparenthesizedExpr(expr->operand.get());
                const bool variable = dynamic_cast<const ast::NameExpr*>(target)
                    || dynamic_cast<const ast::MemberAccessExpr*>(target)
                    || dynamic_cast<const ast::ArrayAccessExpr*>(target);
                const opt<PrimitiveType> numeric = operandType(type);
                const ustr_view operation = expr->op == ast::IncDecOp::PlusPlus ? u"++" : u"--";
                if (!variable)
                {
                    noticeError(SemanticErrorKind::InvalidOperand, sourceUnitId, expr->operand->range, {}, {type},
                                std::nullopt, operation);
                    return TypeId::Invalid;
                }
                checkWriteTarget(*expr->operand);
                if (!numeric || numeric == PrimitiveType::Boolean)
                {
                    return invalidOperand(operation, {type});
                }
            }
            return type;
        }
        if (const auto* selection = dynamic_cast<const ast::SwitchExpr*>(&input))
            return analyzeSwitch(nullptr, selection, expected, sourceUnitId, scopeId);
        if (const auto* expr = dynamic_cast<const ast::ConditionalExpr*>(&input))
        {
            return analyzeConditional(*expr, expected, sourceUnitId, scopeId);
        }
        const auto* thisExpr = dynamic_cast<const ast::ThisExpr*>(&input);
        const auto* superExpr = dynamic_cast<const ast::SuperExpr*>(&input);
        if (thisExpr || superExpr)
        {
            const ustr& qualifier = thisExpr ? thisExpr->qualifier : superExpr->qualifier;
            SymbolId constructing = SymbolId::Invalid;
            bool firstType = true;
            for (ScopeId current = scopeId; current != ScopeId::Invalid; current = queryScope(current).parent)
            {
                const ScopeRecord& scope = queryScope(current);
                if (isStaticContext(scope))
                {
                    noticeError(SemanticErrorKind::NonStaticMember, sourceUnitId, input.range, {}, {}, std::nullopt,
                                thisExpr ? u"this" : u"super");
                    return TypeId::Invalid;
                }
                if (scope.kind == ScopeKind::ConstructorArguments)
                {
                    constructing = querySymbol(scope.owner).owner;
                }
                if (scope.kind != ScopeKind::Type)
                {
                    continue;
                }
                if (firstType && superExpr && !qualifier.empty())
                {
                    ast::TypeNode name;
                    for (ustr_view remaining(qualifier); !remaining.empty();)
                    {
                        const std::size_t dot = remaining.find(u'.');
                        name.nameParts.emplace_back().name = remaining.substr(0, dot);
                        if (dot == ustr_view::npos)
                        {
                            break;
                        }
                        remaining.remove_prefix(dot + 1);
                    }
                    const TypeId resolved = resolveType(name, sourceUnitId, scopeId, false);
                    result.references.erase(&name);
                    result.writtenTypes.erase(&name);
                    const auto* declared = resolved == TypeId::Invalid
                        ? nullptr : std::get_if<DeclaredType>(&queryType(resolved));
                    if (declared && queryAsTypeSymbol(declared->declaration).kind == TypeDeclarationKind::Interface)
                    {
                        const TypeSymbol& owner = queryAsTypeSymbol(scope.owner);
                        const auto direct = std::ranges::find_if(owner.interfaces, [&](TypeId type)
                        {
                            return std::get<DeclaredType>(queryType(type)).declaration == declared->declaration;
                        });
                        if (scope.owner != constructing && direct != owner.interfaces.end()
                            && projectReceiver(owner.superclass, declared->declaration) == TypeId::Invalid
                            && std::ranges::none_of(owner.interfaces, [&](TypeId type)
                            {
                                return type != *direct
                                    && projectReceiver(type, declared->declaration) != TypeId::Invalid;
                            }))
                        {
                            return *direct;
                        }
                        noticeError(SemanticErrorKind::InvalidSuperQualifier, sourceUnitId, input.range,
                                    {}, {}, std::nullopt, qualifier);
                        return TypeId::Invalid;
                    }
                }
                firstType = false;
                if (qualifier.empty() || qualifier == querySymbol(scope.owner).name
                    || qualifier == queryAsTypeSymbol(scope.owner).canonicalName)
                {
                    if (scope.owner == constructing)
                    {
                        noticeError(SemanticErrorKind::NonStaticMember, sourceUnitId, input.range, {}, {}, std::nullopt,
                                    thisExpr ? u"this" : u"super");
                        return TypeId::Invalid;
                    }
                    if (thisExpr)
                    {
                        return declarationType(scope.owner);
                    }
                    return queryAsTypeSymbol(scope.owner).superclass;
                }
                if (jcutils::contains(querySymbol(scope.owner).modifiers, FlagType::Static))
                {
                    noticeError(SemanticErrorKind::NonStaticMember, sourceUnitId, input.range, {}, {}, std::nullopt,
                                thisExpr ? u"this" : u"super");
                    return TypeId::Invalid;
                }
            }

            noticeError(SemanticErrorKind::UnresolvedName, sourceUnitId, input.range, {}, {}, std::nullopt, qualifier);
            return TypeId::Invalid;
        }
        if (dynamic_cast<const ast::NullExpr*>(&input))
        {
            return addType(SpecialType::Null);
        }
        if (dynamic_cast<const ast::StringExpr*>(&input))
        {
            const SymbolId string = resolveTypeSymbol(JAVA_LANG_STRING, sourceUnitId);
            return string == SymbolId::Invalid ? TypeId::Invalid : addType(DeclaredType{.declaration = string});
        }
        if (dynamic_cast<const ast::BooleanExpr*>(&input))
        {
            return typeBoolean();
        }
        if (dynamic_cast<const ast::ByteExpr*>(&input))
        {
            return typeByte();
        }
        if (dynamic_cast<const ast::ShortExpr*>(&input))
        {
            return typeShort();
        }
        if (dynamic_cast<const ast::CharExpr*>(&input))
        {
            return typeChar();
        }
        if (dynamic_cast<const ast::IntExpr*>(&input))
        {
            return typeInt();
        }
        if (dynamic_cast<const ast::LongExpr*>(&input))
        {
            return typeLong();
        }
        if (dynamic_cast<const ast::FloatExpr*>(&input))
        {
            return typeFloat();
        }
        if (dynamic_cast<const ast::DoubleExpr*>(&input))
        {
            return typeDouble();
        }

        return TypeId::Invalid;
    }
} // namespace javac::semantic
