#include "JavaSourceRenderTool.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <unordered_set>

#include "main/core/def/GeneratedNames.h"
#include "RenderASTNames.h"
#include "RenderText.h"

namespace javac
{
    namespace
    {
        using namespace symbolic;
        using semantic::SymbolId;
        using semantic::TypeId;

        std::string identifier(std::string name)
        {
            for (char& ch : name)
                if (ch == '-')
                    ch = '$';
            return name;
        }

        std::string indent(unsigned depth)
        {
            return std::string(depth * 4, ' ');
        }

        void append(std::string& list, std::string value, std::string_view separator)
        {
            if (value.empty())
                return;
            if (!list.empty())
                list += separator;
            list += value;
        }

        template<class Range, class Render>
        std::string list(const Range& items, Render render, std::string_view separator = ", ")
        {
            std::string result;
            for (const auto& item : items)
                append(result, render(item), separator);
            return result;
        }


        template<class T, class Render>
        std::string nodes(const std::vector<uptr<T>>& items, Render render, std::string_view separator = ", ",
            std::size_t skip = 0)
        {
            std::string result;
            for (std::size_t i = skip; i < items.size(); ++i)
                append(result, render(*items[i]), separator);
            return result;
        }

        TypeId writtenType(const TypeNode* node, TypeId fallback = TypeId::Invalid)
        {
            return node && node->type != TypeId::Invalid ? node->type : fallback;
        }

        std::string outputName(const Symbol* record, ustr_view fallback = {})
        {
            auto name = identifier(EncodingTool::utf16ToUtf8(record ? ustr_view(record->name) : fallback));
            if (record && record->name.starts_with(u"cppjavac-"))
                if (const auto* variable = std::get_if<semantic::VariableSymbol>(&record->data);
                    variable && (variable->kind == semantic::VariableKind::Local
                        || variable->kind == semantic::VariableKind::CatchParameter))
                    name += '$' + std::to_string(static_cast<std::uint32_t>(record->id));
            return name;
        }

        std::string simpleName(const NamedDeclaration& node) { return outputName(node.symbol, node.name); }
        std::string simpleName(const Reference& node) { return outputName(node.reference, node.name); }

        using source_render_detail::EnumBody;

        class Renderer
        {
        public:
            explicit Renderer(const SymbolicAST& ast);
            std::string unit(const CompilationUnit& unit);
            std::string methodDeclaration(const MethodDecl& method) const;

        private:
            const SymbolicAST& ast;
            std::unordered_map<SymbolId, const TypeDecl*> classes;
            std::unordered_set<SymbolId> topLevel;
            std::unordered_set<SymbolId> liftedTypes;
            std::unordered_map<SymbolId, std::vector<const TypeDecl*>> liftedClasses;
            std::unordered_map<SymbolId, const Expr*> interfaceInitializers;
            SymbolId owner = SymbolId::Invalid;

            void index(const TypeDecl& node, bool top);
            const Symbol* symbol(SymbolId id) const;
            std::string className(SymbolId id, bool qualified = true) const;
            std::string type(TypeId id, bool argument = false, bool intersection = false) const;
            std::string modifiers(const std::vector<uptr<ModifierFlag>>& flags, unsigned depth,
                bool omitStatic = false, bool omitPrivate = false);
            std::string annotation(const Annotation& node, unsigned depth);
            std::string parameter(const ParameterDecl& node, unsigned depth, bool varargs = false);
            std::string variables(const VariableDecl& node, unsigned depth);
            std::string declaration(const Decl& node, unsigned depth);
            std::string genericParameter(const GenericParameter& node) const;
            std::string classDecl(const TypeDecl& node, unsigned depth);
            std::string callable(const ExecutableDecl& node, unsigned depth);
            EnumBody enumBody(const TypeDecl& node) const;
            bool omitEnumMember(const Decl& node, const semantic::TypeSymbol& symbol, const EnumBody& body) const;
            bool enumSetup(const Statement& node) const;
            std::string block(const BlockStatement* node, unsigned depth, bool enumConstructor = false,
                bool enumInitializer = false, bool constructor = false);
            std::string statement(const Statement& node, unsigned depth);
            std::string branch(const Statement* node, unsigned depth);
            std::string switchBody(const SwitchBody& node, unsigned depth);
            std::string expression(const Expr* node, unsigned depth, bool nested = false);
            std::string pattern(const Pattern& node, unsigned depth);
            std::string callArguments(const CallExpr& node, unsigned depth);
            std::string update(const UpdateExpr& node, unsigned depth);
            std::string assignmentTarget(const Expr* node, unsigned depth);
            std::string module(const ModuleDecl& node, unsigned depth);
        };

        const AssignExpr* fieldAssignment(const Statement& node)
        {
            const auto* statement = dynamic_cast<const ExprStatement*>(&node);
            return statement ? dynamic_cast<const AssignExpr*>(statement->expression.get()) : nullptr;
        }

        const Symbol* reference(const Expr* node)
        {
            const auto* bound = dynamic_cast<const Reference*>(node);
            return bound ? bound->reference : nullptr;
        }

        Renderer::Renderer(const SymbolicAST& ast) : ast(ast)
        {
            for (const auto& [file, unit] : ast.units)
                for (const auto& declaration : unit.decls)
                    if (const auto* type = dynamic_cast<const TypeDecl*>(declaration.get()))
                        index(*type, true);
        }

        void Renderer::index(const TypeDecl& node, bool top)
        {
            const auto id = node.symbol->id;
            classes.emplace(id, &node);
            if (top)
            {
                const auto* enclosing = symbol(node.symbol->owner);
                if (enclosing && std::holds_alternative<semantic::TypeSymbol>(enclosing->data))
                {
                    liftedClasses[enclosing->id].push_back(&node);
                    liftedTypes.insert(id);
                }
                else
                    topLevel.insert(id);
            }

            const bool interface = dynamic_cast<const InterfaceDecl*>(&node) || dynamic_cast<const AnnotationDecl*>(&node);
            for (const auto& member : node.members)
            {
                if (const auto* nested = dynamic_cast<const TypeDecl*>(member.get()))
                    index(*nested, false);
                const auto* init = dynamic_cast<const InitializerDecl*>(member.get());
                if (!interface || !init || !init->isStatic || !init->body)
                    continue;
                for (const auto& step : init->body->statements)
                {
                    const auto* assignment = fieldAssignment(*step);
                    const auto* field = assignment ? reference(assignment->left.get()) : nullptr;
                    if (field && field->owner == id && assignment->right)
                        interfaceInitializers.try_emplace(field->id, assignment->right.get());
                }
            }
        }

        const Symbol* Renderer::symbol(SymbolId id) const
        {
            const auto found = ast.symbols.find(id);
            return found == ast.symbols.end() ? nullptr : &found->second;
        }

        std::string literal(const ConstantValue& value)
        {
            return std::visit([]<class T>(const T& item) -> std::string
            {
                if constexpr (std::is_same_v<T, ustr>)
                    return render::quoteUtf16(item);
                else if constexpr (std::is_same_v<T, jchar>)
                    return render::quoteUtf16(ustr_view(&item, 1), '\'');
                else if constexpr (std::is_same_v<T, jboolean>)
                    return item ? "true" : "false";
                else if constexpr (std::is_floating_point_v<T>)
                {
                    constexpr bool single = std::is_same_v<T, jfloat>;
                    const std::string wrapper = single ? "java.lang.Float." : "java.lang.Double.";
                    if (std::isnan(item))
                        return wrapper + "NaN";
                    if (std::isinf(item))
                        return wrapper + (item > 0 ? "POSITIVE_INFINITY" : "NEGATIVE_INFINITY");
                    char buffer[128];
                    const auto conversion = std::to_chars(buffer, buffer + sizeof(buffer), item);
                    std::string result(buffer, conversion.ptr);
                    if (result.find_first_of(".eE") == std::string::npos)
                        result += ".0";
                    return result + (single ? "F" : "");
                }
                else if constexpr (std::is_same_v<T, jlong>)
                    return std::to_string(item) + 'L';
                else if constexpr (std::is_same_v<T, jshort>)
                    return "(short) " + std::to_string(item);
                else if constexpr (std::is_same_v<T, jbyte>)
                    return "(byte) " + std::to_string(item);
                else
                    return std::to_string(item);
            }, value);
        }

        std::string Renderer::className(SymbolId id, bool qualified) const
        {
            const auto* record = symbol(id);
            if (!record)
                return "java.lang.Object";
            auto name = identifier(EncodingTool::utf16ToUtf8(record->name));
            if (topLevel.contains(id))
            {
                auto binary = identifier(EncodingTool::utf16ToUtf8(std::get<semantic::TypeSymbol>(record->data).binaryName));
                return qualified ? binary : binary.substr(binary.find_last_of('.') + 1);
            }
            if (!qualified)
            {
                if (liftedTypes.contains(id))
                {
                    const auto& enclosing = std::get<semantic::TypeSymbol>(ast.symbols.at(record->owner).data);
                    const auto& current = std::get<semantic::TypeSymbol>(record->data);
                    return identifier(EncodingTool::utf16ToUtf8(ustr_view(current.binaryName).substr(enclosing.binaryName.size() + 1)));
                }
                return name.substr(name.find_last_of('.') + 1);
            }
            if (classes.contains(id))
                return className(record->owner) + '.' + className(id, false);
            return identifier(EncodingTool::utf16ToUtf8(record->qualifiedName));
        }

        std::string Renderer::type(TypeId id, bool argument, bool intersection) const
        {
            const auto found = ast.types.find(id);
            if (found == ast.types.end())
                return "java.lang.Object";
            return std::visit([&]<class T>(const T& item) -> std::string
            {
                if constexpr (std::is_same_v<T, PrimitiveType>)
                    return std::string(render::enumName(item));
                else if constexpr (std::is_same_v<T, semantic::SpecialType>)
                    return item == semantic::SpecialType::Void ? "void" : "java.lang.Object";
                else if constexpr (std::is_same_v<T, semantic::DeclaredType>)
                {
                    auto name = className(item.declaration);
                    const auto indexed = classes.find(item.declaration);
                    const bool hasCapturedState = indexed != classes.end()
                        && (indexed->second->outerField || !indexed->second->captures.empty());
                    if (item.enclosingType != TypeId::Invalid && !topLevel.contains(item.declaration) && !hasCapturedState)
                        name = type(item.enclosingType) + '.' + className(item.declaration, false);
                    if (!item.arguments.empty())
                        name += '<' + list(item.arguments, [&](TypeId arg) { return type(arg, true); }) + '>';
                    return name;
                }
                else if constexpr (std::is_same_v<T, semantic::ArrayType>)
                    return type(item.component) + "[]";
                else if constexpr (std::is_same_v<T, semantic::TypeVariable>)
                    return EncodingTool::utf16ToUtf8(ast.symbols.at(item.declaration).name);
                else if constexpr (std::is_same_v<T, semantic::WildcardType>)
                {
                    if (!argument)
                        return item.kind == semantic::WildcardKind::Extends ? type(item.bound) : "java.lang.Object";
                    if (item.kind == semantic::WildcardKind::Extends)
                        return "? extends " + type(item.bound);
                    if (item.kind == semantic::WildcardKind::Super)
                        return "? super " + type(item.bound);
                    return "?";
                }
                else if constexpr (std::is_same_v<T, semantic::CapturedType>)
                    return type(item.wildcard, argument);
                else
                {
                    if (intersection)
                        return list(item.bounds, [&](TypeId bound) { return type(bound); }, " & ");
                    for (TypeId bound : item.bounds)
                        if (const auto result = type(bound); result != "java.lang.Object")
                            return result;
                    return "java.lang.Object";
                }
            }, found->second);
        }

        std::string Renderer::annotation(const Annotation& node, unsigned depth)
        {
            auto name = node.reference ? className(node.reference->id) : simpleName(node);
            auto args = nodes(node.arguments, [&](const AnnotationArg& item)
            {
                auto value = expression(item.value.get(), depth);
                auto key = outputName(item.reference, item.argumentName.value_or(ustr{}));
                return key.empty() ? value : key + " = " + value;
            });
            return '@' + name + (args.empty() ? "" : '(' + args + ')');
        }

        std::string Renderer::modifiers(const std::vector<uptr<ModifierFlag>>& flags, unsigned depth, bool omitStatic, bool omitPrivate)
        {
            auto result = nodes(flags, [&](const ModifierFlag& item) -> std::string
            {
                if (item.annotation)
                    return annotation(*item.annotation, depth);
                if (item.flagType && (!omitStatic || *item.flagType != FlagType::Static)
                    && (!omitPrivate || *item.flagType != FlagType::Private))
                    return std::string(render::enumName(*item.flagType));
                return {};
            }, " ");
            return result.empty() ? result : result + ' ';
        }

        std::string Renderer::parameter(const ParameterDecl& node, unsigned depth, bool varargs)
        {
            auto declaredType = type(node.type == TypeId::Invalid ? writtenType(node.declaredType.get()) : node.type);
            if ((varargs || node.varargs) && declaredType.ends_with("[]"))
                declaredType.replace(declaredType.size() - 2, 2, "...");
            return modifiers(node.modifiers, depth) + declaredType + ' ' + simpleName(node);
        }

        std::string Renderer::variables(const VariableDecl& node, unsigned depth)
        {
            if (node.declarators.empty())
                return {};
            const auto& first = *node.declarators.front();
            const bool interfaceField = first.symbol && interfaceInitializers.contains(first.symbol->id);
            auto result = modifiers(node.modifiers, depth, false, interfaceField)
                + type(writtenType(node.declaredType.get(), first.type)) + ' ';
            result += nodes(node.declarators, [&](const VariableDeclarator& item)
            {
                auto name = simpleName(item);
                for (std::size_t i = 0; i < item.dimensions.size(); ++i)
                    name += "[]";
                const auto* initial = item.initializer.get();
                if (!initial && item.symbol)
                    if (const auto found = interfaceInitializers.find(item.symbol->id); found != interfaceInitializers.end())
                        initial = found->second;
                if (initial)
                    name += " = " + expression(initial, depth);
                return name;
            });
            return result;
        }

        bool Renderer::enumSetup(const Statement& node) const
        {
            const auto* assignment = fieldAssignment(node);
            const auto* field = assignment ? reference(assignment->left.get()) : nullptr;
            const auto* variable = field ? std::get_if<semantic::VariableSymbol>(&field->data) : nullptr;
            return variable && field->owner == owner && (variable->kind == semantic::VariableKind::EnumConstant
                || field->name == generated::ENUM_VALUES);
        }

        EnumBody Renderer::enumBody(const TypeDecl& node) const
        {
            EnumBody result;
            for (const auto& item : node.members)
            {
                const auto* init = dynamic_cast<const InitializerDecl*>(item.get());
                if (!init || !init->isStatic || !init->body)
                    continue;
                for (const auto& step : init->body->statements)
                {
                    if (!enumSetup(*step))
                        continue;
                    const auto& assignment = *fieldAssignment(*step);
                    const auto* created = dynamic_cast<const NewExpr*>(assignment.right.get());
                    if (!created)
                        continue;
                    result.constants.emplace(reference(assignment.left.get())->id, created);
                    if (const auto* ctor = created->reference; ctor && ctor->owner != owner)
                        result.subclasses.insert(ctor->owner);
                }
            }
            return result;
        }

        bool Renderer::omitEnumMember(const Decl& node, const semantic::TypeSymbol& symbol, const EnumBody& body) const
        {
            const auto id = node.symbol ? node.symbol->id : SymbolId::Invalid;
            if (id != SymbolId::Invalid && (body.subclasses.contains(id) || id == symbol.enumValuesMethod
                || id == symbol.enumValueOfMethod))
                return true;
            if (const auto* field = dynamic_cast<const FieldDecl*>(&node); field && !field->declarators.empty())
            {
                const auto* declared = field->declarators.front()->symbol;
                if (declared && (body.constants.contains(declared->id) || declared->name == generated::ENUM_VALUES))
                    return true;
            }
            const auto* ctor = dynamic_cast<const ConstructorDecl*>(&node);
            return ctor && !ctor->parameters.empty() && ctor->parameters.front()->symbol
                && ctor->parameters.front()->symbol->name == generated::ENUM_BRIDGE;
        }

        std::string Renderer::genericParameter(const GenericParameter& node) const
        {
            auto bounds = nodes(node.bounds, [&](const TypeNode& item) { return type(item.type); }, " & ");
            return simpleName(node) + (bounds.empty() ? "" : " extends " + bounds);
        }

        std::string Renderer::classDecl(const TypeDecl& node, unsigned depth)
        {
            const auto previous = owner;
            owner = node.symbol->id;
            const auto& classInfo = std::get<semantic::TypeSymbol>(node.symbol->data);
            const auto pad = indent(depth);
            const bool top = topLevel.contains(owner);
            auto head = modifiers(node.modifiers, depth, top);
            if (!top && head.find("static ") == std::string::npos)
            {
                if (node.outerField || liftedTypes.contains(owner))
                    head += "static ";
            }

            const auto* classNode = dynamic_cast<const ClassDecl*>(&node);
            const auto* interfaceNode = dynamic_cast<const InterfaceDecl*>(&node);
            const auto* recordNode = dynamic_cast<const RecordDecl*>(&node);
            const bool annotationType = dynamic_cast<const AnnotationDecl*>(&node) != nullptr;
            const bool enumeration = dynamic_cast<const EnumDecl*>(&node) != nullptr;
            head += classNode ? "class " : interfaceNode ? "interface " : recordNode ? "record "
                : annotationType ? "@interface " : "enum ";
            head += className(owner, false);
            const auto* parameters = classNode ? &classNode->typeParameters : interfaceNode ? &interfaceNode->typeParameters
                : recordNode ? &recordNode->typeParameters : nullptr;
            if (parameters && !parameters->empty())
                head += '<' + nodes(*parameters, [&](const GenericParameter& item) { return genericParameter(item); }) + '>';
            if (recordNode)
                head += '(' + nodes(recordNode->components, [&](const RecordComponent& item)
                {
                    auto declared = type(item.type == TypeId::Invalid ? writtenType(item.declaredType.get()) : item.type);
                    if (item.varargs && declared.ends_with("[]"))
                        declared.replace(declared.size() - 2, 2, "...");
                    return declared + ' ' + simpleName(item);
                }) + ')';
            if (classNode && classInfo.superclass != TypeId::Invalid && type(classInfo.superclass) != "java.lang.Object")
                head += " extends " + type(classInfo.superclass);
            if (!classInfo.interfaces.empty() && !annotationType)
            {
                head += interfaceNode ? " extends " : " implements ";
                head += list(classInfo.interfaces, [&](TypeId id) { return type(id); });
            }
            const auto* permits = classNode ? &classNode->permittedTypes : interfaceNode ? &interfaceNode->permittedTypes : nullptr;
            if (permits && !permits->empty())
                head += " permits " + nodes(*permits, [&](const TypeNode& item) { return type(item.type); });

            const auto enumerationBody = enumeration ? enumBody(node) : EnumBody{};
            std::string content;
            if (enumeration)
            {
                auto constants = list(classInfo.enumConstants, [&](SymbolId id)
                {
                    auto result = indent(depth + 1) + outputName(symbol(id));
                    if (const auto found = enumerationBody.constants.find(id); found != enumerationBody.constants.end())
                    {
                        const auto& created = *found->second;
                        auto args = nodes(created.arguments, [&](const Expr& arg) { return expression(&arg, depth + 1); }, ", ", 2);
                        if (!args.empty())
                            result += '(' + args + ')';
                        if (const auto* ctor = created.reference; ctor && enumerationBody.subclasses.contains(ctor->owner))
                        {
                            const auto enumOwner = owner;
                            owner = ctor->owner;
                            result += " {\n" + nodes(classes.at(owner)->members, [&](const Decl& item)
                            {
                                return dynamic_cast<const ConstructorDecl*>(&item) ? "" : declaration(item, depth + 2);
                            }, "\n\n") + '\n' + indent(depth + 1) + '}';
                            owner = enumOwner;
                        }
                    }
                    return result;
                }, ",\n");
                content = (constants.empty() ? indent(depth + 1) : constants) + ';';
            }
            append(content, nodes(node.members, [&](const Decl& item)
            {
                if (enumeration && omitEnumMember(item, classInfo, enumerationBody))
                    return std::string{};
                return declaration(item, depth + 1);
            }, "\n\n"), "\n\n");
            if (const auto lifted = liftedClasses.find(owner); lifted != liftedClasses.end())
                append(content, list(lifted->second, [&](const TypeDecl* item) { return declaration(*item, depth + 1); }, "\n\n"), "\n\n");
            owner = previous;
            return pad + head + " {\n" + (content.empty() ? "" : content + '\n') + pad + '}';
        }

        std::string Renderer::methodDeclaration(const MethodDecl& method) const
        {
            const auto& executable = std::get<semantic::ExecutableSymbol>(method.symbol->data);
            const auto keywords = [](const auto& modifiers)
            {
                std::string result;
                for (const auto& modifier : modifiers)
                    if (modifier->flagType)
                        result += std::string(render::enumName(*modifier->flagType)) + ' ';
                return result;
            };
            const auto parameters = nodes(method.parameters, [&](const ParameterDecl& parameter)
            {
                auto declaredType = type(parameter.type);
                if (executable.isVarargs && &parameter == method.parameters.back().get())
                    declaredType.replace(declaredType.size() - 2, 2, "...");
                return keywords(parameter.modifiers) + declaredType + ' '
                    + EncodingTool::utf16ToUtf8(parameter.symbol->name);
            });
            return keywords(method.modifiers) + type(executable.returnType) + ' '
                + EncodingTool::utf16ToUtf8(method.symbol->name) + '(' + parameters + ')';
        }

        std::string Renderer::callable(const ExecutableDecl& node, unsigned depth)
        {
            const auto* ctor = dynamic_cast<const ConstructorDecl*>(&node);
            const auto* writtenMethod = dynamic_cast<const MethodDecl*>(&node);
            const auto* method = node.symbol ? std::get_if<semantic::ExecutableSymbol>(&node.symbol->data) : nullptr;
            const auto pad = indent(depth);
            if (method && method->isBridge)
                return pad + "// Erasure bridge: " + simpleName(node) + '('
                    + nodes(node.parameters, [&](const ParameterDecl& item) { return parameter(item, depth); }) + ')';
            const bool enumeration = ctor && dynamic_cast<const EnumDecl*>(classes.at(owner));
            const std::size_t skip = enumeration && !node.parameters.empty() ? 2 : 0;
            auto result = pad + modifiers(node.modifiers, depth);
            if (!node.typeParameters.empty())
                result += '<' + nodes(node.typeParameters, [&](const GenericParameter& item) { return genericParameter(item); }) + "> ";
            if (writtenMethod)
            {
                const auto resolved = method ? method->returnType : TypeId::Invalid;
                result += type(resolved == TypeId::Invalid ? writtenType(writtenMethod->writtenReturnType.get()) : resolved) + ' ';
            }
            result += ctor ? className(owner, false) : simpleName(node);
            if (!ctor || !ctor->isCompact)
                result += '(' + nodes(node.parameters, [&](const ParameterDecl& item)
                {
                    const bool varargs = method && method->isVarargs && !method->parameters.empty() && item.symbol
                        && method->parameters.back() == item.symbol->id;
                    return parameter(item, depth, varargs);
                }, ", ", skip) + ')';
            if (method && !method->thrownTypes.empty())
                result += " throws " + list(method->thrownTypes, [&](TypeId id) { return type(id); });
            if (writtenMethod && writtenMethod->defaultValue)
                result += " default " + expression(writtenMethod->defaultValue.get(), depth);
            return node.body ? result + ' ' + block(node.body.get(), depth, enumeration, false, ctor != nullptr) : result + ';';
        }

        std::string Renderer::declaration(const Decl& node, unsigned depth)
        {
            const auto pad = indent(depth);
            if (const auto* type = dynamic_cast<const TypeDecl*>(&node))
                return classDecl(*type, depth);
            if (const auto* method = dynamic_cast<const ExecutableDecl*>(&node))
                return callable(*method, depth);
            if (const auto* vars = dynamic_cast<const VariableDecl*>(&node))
            {
                if (!vars->declarators.empty() && vars->declarators.front()->symbol
                    && vars->declarators.front()->symbol->name.starts_with(u"cppjavac-structure-"))
                    return nodes(vars->declarators, [&](const VariableDeclarator& item)
                    {
                        return pad + modifiers(vars->modifiers, depth) + type(item.type) + ' '
                            + simpleName(item) + " = " + expression(item.initializer.get(), depth) + ';';
                    }, "\n");
                return pad + variables(*vars, depth) + ';';
            }
            if (const auto* initializer = dynamic_cast<const InitializerDecl*>(&node))
            {
                if (!initializer->isStatic && initializer->body && initializer->body->isSharedInitializer)
                    return {};
                const auto* enclosing = classes.at(owner);
                if (dynamic_cast<const InterfaceDecl*>(enclosing) || dynamic_cast<const AnnotationDecl*>(enclosing))
                    return {}; // Java requires static interface field initialization at the declaration.
                const auto rendered = block(initializer->body.get(), depth, false, dynamic_cast<const EnumDecl*>(enclosing) != nullptr);
                return rendered == "{}" ? "" : pad + (initializer->isStatic ? "static " : "") + rendered;
            }
            if (dynamic_cast<const EmptyDecl*>(&node))
                return {};
            return pad + "// Unrepresentable declaration @" + std::to_string(static_cast<std::uint32_t>(node.id));
        }

        std::string Renderer::block(const BlockStatement* node, unsigned depth, bool enumConstructor,
            bool enumInitializer, bool constructor)
        {
            if (!node)
                return "{}";
            std::string firstCall;
            auto contents = nodes(node->statements, [&](const Statement& item)
            {
                if (enumInitializer && enumSetup(item))
                    return std::string{};
                if (const auto* call = constructor ? dynamic_cast<const ConstructorCallStatement*>(&item) : nullptr)
                {
                    if (enumConstructor && call->isSuper)
                        return std::string{};
                    firstCall = enumConstructor ? indent(depth + 1) + "this(" + nodes(call->arguments,
                        [&](const Expr& arg) { return expression(&arg, depth + 1); }, ", ", 2) + ");"
                        : statement(item, depth + 1);
                    return std::string{};
                }
                return statement(item, depth + 1);
            }, "\n");
            append(firstCall, smove(contents), "\n");
            return firstCall.empty() ? "{}" : "{\n" + firstCall + '\n' + indent(depth) + '}';
        }

        std::string Renderer::branch(const Statement* node, unsigned depth)
        {
            if (!node)
                return "{}";
            if (const auto* body = dynamic_cast<const BlockStatement*>(node))
                return block(body, depth);
            return "{\n" + statement(*node, depth + 1) + '\n' + indent(depth) + '}';
        }

        std::string Renderer::switchBody(const SwitchBody& node, unsigned depth)
        {
            auto body = nodes(node.cases, [&](const SwitchCase& arm)
            {
                const auto* value = arm.ruleExpr.get();
                const auto* rule = arm.ruleStatement.get();
                auto labels = nodes(arm.labels, [&](const SwitchLabel& label)
                {
                    std::string head = nodes(label.caseExprs, [&](const Expr& item) { return expression(&item, depth + 1); });
                    append(head, nodes(label.patterns, [&](const Pattern& item) { return pattern(item, depth + 1); }), ", ");
                    if (label.hasDefault)
                        append(head, "default", ", ");
                    if (head != "default")
                        head = "case " + head;
                    if (label.guardExpr)
                        head += " when " + expression(label.guardExpr.get(), depth + 1);
                    return indent(depth + 1) + head + (value || rule ? " -> " : ":");
                }, "\n");
                if (value)
                    return labels + expression(value, depth + 1) + ';';
                if (rule)
                {
                    if (dynamic_cast<const ThrowStatement*>(rule) || dynamic_cast<const ExprStatement*>(rule))
                        return labels + statement(*rule, depth + 1).substr(indent(depth + 1).size());
                    return labels + branch(rule, depth + 1);
                }
                append(labels, nodes(arm.statements, [&](const Statement& item) { return statement(item, depth + 2); }, "\n"), "\n");
                return labels;
            }, "\n");
            return "switch (" + expression(node.selectorExpr.get(), depth) + ") {\n" + body + '\n' + indent(depth) + '}';
        }

        std::string Renderer::statement(const Statement& node, unsigned depth)
        {
            const auto pad = indent(depth);
            const auto expr = [&](const uptr<Expr>& item) { return expression(item.get(), depth); };
            const auto body = [&](const auto& item) { return branch(item.get(), depth); };
            const auto label = [](ustr_view value) { return identifier(EncodingTool::utf16ToUtf8(value)); };
            if (const auto* item = dynamic_cast<const BlockStatement*>(&node))
                return pad + block(item, depth);
            if (const auto* item = dynamic_cast<const DeclStatement*>(&node))
                return item->declaration ? declaration(*item->declaration, depth) : pad + ';';
            if (const auto* item = dynamic_cast<const ExprStatement*>(&node))
            {
                if (const auto* value = dynamic_cast<const ConversionExpr*>(item->expression.get()))
                    return pad + type(value->type) + " cppjavac$discarded$"
                        + std::to_string(static_cast<std::uint32_t>(value->id)) + " = " + expr(item->expression) + ';';
                return pad + expr(item->expression) + ';';
            }
            if (dynamic_cast<const EmptyStatement*>(&node))
                return pad + ';';
            if (const auto* item = dynamic_cast<const ReturnStatement*>(&node))
                return pad + "return" + (item->value ? ' ' + expr(item->value) : "") + ';';
            if (const auto* item = dynamic_cast<const ThrowStatement*>(&node))
                return pad + "throw " + expr(item->value) + ';';
            if (const auto* item = dynamic_cast<const YieldStatement*>(&node))
                return pad + "yield " + expr(item->value) + ';';
            if (const auto* item = dynamic_cast<const ConstructorCallStatement*>(&node))
            {
                auto qualifier = expr(item->qualifier);
                if (!qualifier.empty())
                    qualifier += '.';
                return pad + qualifier + (item->isSuper ? "super(" : "this(")
                    + nodes(item->arguments, [&](const Expr& arg) { return expression(&arg, depth); }) + ");";
            }
            if (const auto* item = dynamic_cast<const InstanceInitStatement*>(&node))
                return item->initializer ? pad + block(item->initializer, depth) : pad + "// Missing instance initializer";
            if (const auto* item = dynamic_cast<const IfStatement*>(&node))
            {
                auto result = pad + "if (" + expr(item->condition) + ") " + body(item->thenBranch);
                if (item->elseBranch)
                    result += " else " + body(item->elseBranch);
                return result;
            }
            if (const auto* item = dynamic_cast<const WhileStatement*>(&node))
                return pad + "while (" + expr(item->condition) + ") " + body(item->body);
            if (const auto* item = dynamic_cast<const DoWhileStatement*>(&node))
                return pad + "do " + body(item->body) + " while (" + expr(item->condition) + ");";
            if (const auto* item = dynamic_cast<const ForStatement*>(&node))
            {
                auto initializer = item->initializerDecl ? variables(*item->initializerDecl, depth)
                    : nodes(item->initializerExprs, [&](const Expr& arg) { return expression(&arg, depth); });
                return pad + "for (" + initializer + "; " + expr(item->condition) + "; "
                    + nodes(item->updateExprs, [&](const Expr& arg) { return expression(&arg, depth); }) + ") " + body(item->body);
            }
            if (const auto* item = dynamic_cast<const LabeledStatement*>(&node))
                return item->statement ? pad + label(item->label) + ": " + statement(*item->statement, depth).substr(pad.size())
                    : pad + ';';
            if (const auto* item = dynamic_cast<const BreakStatement*>(&node))
                return pad + "break" + (item->label ? ' ' + label(*item->label) : "") + ';';
            if (const auto* item = dynamic_cast<const ContinueStatement*>(&node))
                return pad + "continue" + (item->label ? ' ' + label(*item->label) : "") + ';';
            if (const auto* item = dynamic_cast<const GotoStatement*>(&node))
                return pad + "/* goto " + label(item->label) + " */;";
            if (const auto* item = dynamic_cast<const SynchronizedStatement*>(&node))
                return pad + "synchronized (" + expr(item->monitorExpr) + ") " + body(item->body);
            if (const auto* item = dynamic_cast<const TryStatement*>(&node))
            {
                auto result = pad + "try " + body(item->tryBlock);
                result += nodes(item->catches, [&](const CatchClause& clause)
                {
                    auto types = nodes(clause.exceptionTypes, [&](const TypeNode& option) { return type(option.type); }, " | ");
                    if (types.empty())
                        types = type(clause.type);
                    return " catch (" + modifiers(clause.modifiers, depth) + types + ' ' + simpleName(clause) + ") " + body(clause.body);
                }, "");
                if (item->finallyBlock)
                    result += " finally " + body(item->finallyBlock);
                return result;
            }
            if (const auto* item = dynamic_cast<const SwitchStatement*>(&node))
                return pad + switchBody(*item, depth);
            return pad + "// Unrepresentable statement @" + std::to_string(static_cast<std::uint32_t>(node.id));
        }

        const Expr* unconverted(const Expr* node)
        {
            for (;;)
            {
                if (const auto* conversion = dynamic_cast<const ConversionExpr*>(node))
                    node = conversion->value.get();
                else if (const auto* paren = dynamic_cast<const ParenExpr*>(node))
                    node = paren->expression.get();
                else
                    return node;
            }
        }

        std::string_view binaryOperator(const BinaryExpr& node)
        {
            if (const auto* item = dynamic_cast<const ArithmeticExpr*>(&node)) return render::enumName(item->op);
            if (const auto* item = dynamic_cast<const CompareExpr*>(&node)) return render::enumName(item->op);
            if (const auto* item = dynamic_cast<const LogicalExpr*>(&node)) return render::enumName(item->op);
            if (const auto* item = dynamic_cast<const BitwiseExpr*>(&node)) return render::enumName(item->op);
            if (const auto* item = dynamic_cast<const ShiftExpr*>(&node)) return render::enumName(item->op);
            if (const auto* item = dynamic_cast<const AssignExpr*>(&node)) return render::enumName(item->op);
            return {};
        }

        std::string Renderer::assignmentTarget(const Expr* node, unsigned depth)
        {
            if (const auto* item = dynamic_cast<const MemberAccessExpr*>(node))
                if (dynamic_cast<const TypeReference*>(item->receiver.get()) && item->reference && item->reference->owner == owner
                    && std::ranges::find(item->reference->modifiers, FlagType::Final) != item->reference->modifiers.end())
                    return simpleName(*item);
            return expression(node, depth, true);
        }

        std::string Renderer::update(const UpdateExpr& node, unsigned depth)
        {
            const auto target = assignmentTarget(node.target.get(), depth);
            const auto* value = unconverted(node.value.get());
            if (const auto* binary = dynamic_cast<const BinaryExpr*>(value))
            {
                const auto* left = dynamic_cast<const UpdateValueExpr*>(unconverted(binary->left.get()));
                const auto* right = binary->right.get();
                if (left && left->updateTarget == node.id && right)
                {
                    const auto op = binaryOperator(*binary);
                    const auto* constant = dynamic_cast<const IntExpr*>(unconverted(right));
                    if ((op == "+" || op == "-") && constant && constant->value == 1
                        && (node.returnOldValue || node.type == left->type))
                    {
                        const auto token = op == "+" ? "++" : "--";
                        return node.returnOldValue ? target + token : token + target;
                    }
                    if (!node.returnOldValue && !op.empty())
                        return target + ' ' + std::string(op) + "= " + expression(right, depth, true);
                }
            }
            if (const auto* call = dynamic_cast<const CallExpr*>(value); call && !call->arguments.empty())
            {
                // Lowered String += passes the old value as the first element of the array.
                const auto* array = dynamic_cast<const NewArrayExpr*>(call->arguments.front().get());
                if (array && array->initializer && !array->initializer->elements.empty())
                {
                    const auto& elements = array->initializer->elements;
                    const auto* old = dynamic_cast<const UpdateValueExpr*>(unconverted(elements.front().get()));
                    if (old && old->updateTarget == node.id)
                    {
                        auto rhs = nodes(elements, [&](const Expr& item) { return expression(&item, depth, true); }, " + ", 1);
                        if (!rhs.empty())
                            return target + " += \"\" + " + rhs;
                    }
                }
            }
            return target + " = /* unrepresentable update @" + std::to_string(static_cast<std::uint32_t>(node.id)) + " */ " + target;
        }

        std::string Renderer::callArguments(const CallExpr& node, unsigned depth)
        {
            const auto normal = [&]
            {
                return nodes(node.arguments, [&](const Expr& item) { return expression(&item, depth); });
            };
            if (!node.invocation || node.invocation->signature.parameterTypes.size() != 1 || node.arguments.size() != 1)
                return normal();
            const auto* method = node.invocation->target;
            const auto* declaringClass = method ? symbol(method->owner) : nullptr;
            if (!declaringClass || !((declaringClass->qualifiedName == JAVA_LANG_STRING && method->name == u"valueOf")
                || (declaringClass->qualifiedName == u"java.lang.StringBuilder" && method->name == u"append")))
                return normal();

            const auto formal = node.invocation->signature.parameterTypes.front();
            const auto found = ast.types.find(formal);
            const auto* declared = found == ast.types.end() ? nullptr : std::get_if<semantic::DeclaredType>(&found->second);
            const auto* parameterClass = declared ? symbol(declared->declaration) : nullptr;
            const auto& argument = node.arguments.front();
            if (argument->type == formal || !parameterClass || parameterClass->qualifiedName != JAVA_LANG_OBJECT)
                return normal();

            // Preserve the selected Object overload when javac re-reads the source view.
            return '(' + type(formal) + ") " + expression(argument.get(), depth, true);
        }

        std::string Renderer::expression(const Expr* node, unsigned depth, bool nested)
        {
            if (!node)
                return {};
            const auto expr = [&](const uptr<Expr>& value) { return expression(value.get(), depth, true); };
            const auto grouped = [&](std::string value) { return nested ? '(' + value + ')' : value; };
            if (const auto* item = dynamic_cast<const NameExpr*>(node))
            {
                if (const auto* record = item->reference; record && record->owner != owner && symbol(record->owner)
                    && std::holds_alternative<semantic::TypeSymbol>(ast.symbols.at(record->owner).data)
                    && std::ranges::find(record->modifiers, FlagType::Static) != record->modifiers.end())
                    return className(record->owner) + '.' + simpleName(*item);
                return simpleName(*item);
            }
            if (const auto* item = dynamic_cast<const TypeReference*>(node))
                return className(item->reference->id);
            if (const auto* item = dynamic_cast<const MemberAccessExpr*>(node))
                return expr(item->receiver) + '.' + simpleName(*item);
            if (const auto* item = dynamic_cast<const ArrayLength*>(node))
                return expr(item->receiver) + ".length";
            if (const auto* item = dynamic_cast<const ArrayAccessExpr*>(node))
                return expr(item->arrayExpr) + '[' + expression(item->indexExpr.get(), depth) + ']';
            if (const auto* item = dynamic_cast<const ThisExpr*>(node))
                return item->qualifier.empty() ? "this" : identifier(EncodingTool::utf16ToUtf8(item->qualifier)) + ".this";
            if (const auto* item = dynamic_cast<const SuperExpr*>(node))
                return item->qualifier.empty() ? "super" : identifier(EncodingTool::utf16ToUtf8(item->qualifier)) + ".super";
            if (dynamic_cast<const NullExpr*>(node))
                return "null";
            if (const auto* item = dynamic_cast<const Annotation*>(node))
                return annotation(*item, depth);
            if (const auto* item = dynamic_cast<const ParenExpr*>(node))
                return '(' + expression(item->expression.get(), depth) + ')';
            if (const auto* item = dynamic_cast<const AssignExpr*>(node))
            {
                auto value = expr(item->right);
                if (const auto* initializer = dynamic_cast<const ArrayInitializerExpr*>(item->right.get());
                    initializer && !initializer->collectionConstructor)
                    value = "new " + type(item->right->type) + value;
                return grouped(assignmentTarget(item->left.get(), depth) + ' ' + std::string(render::enumName(item->op)) + ' ' + value);
            }
            if (const auto* item = dynamic_cast<const BinaryExpr*>(node))
                return grouped(expr(item->left) + ' ' + std::string(binaryOperator(*item)) + ' ' + expr(item->right));
            if (const auto* item = dynamic_cast<const UnaryExpr*>(node))
                return grouped(std::string(render::enumName(item->op)) + ' ' + expr(item->operand));
            if (const auto* item = dynamic_cast<const UpdateExpr*>(node))
                return grouped(update(*item, depth));
            if (const auto* item = dynamic_cast<const ConditionalExpr*>(node))
                return grouped(expr(item->condition) + " ? " + expr(item->whenTrue) + " : " + expr(item->whenFalse));
            if (const auto* item = dynamic_cast<const CallExpr*>(node))
                return expr(item->callee) + '(' + callArguments(*item, depth) + ')';
            if (const auto* item = dynamic_cast<const NewExpr*>(node))
            {
                if (!std::ranges::is_sorted(item->argumentParameterOrder))
                {
                    std::string fields;
                    for (std::size_t i = 0; i < item->argumentDesignators.size(); ++i)
                        append(fields, "." + EncodingTool::utf16ToUtf8(item->argumentDesignators[i])
                            + " = " + expr(item->arguments[i]), ", ");
                    return '{' + fields + '}';
                }
                const auto qualifier = expr(item->qualifier);
                auto name = type(writtenType(item->classType.get(), item->type));
                if (!qualifier.empty() && item->reference)
                    name = className(item->reference->owner, false);
                return (qualifier.empty() ? "" : qualifier + '.') + "new " + name + '('
                    + nodes(item->arguments, [&](const Expr& arg) { return expression(&arg, depth); }) + ')';
            }
            if (const auto* item = dynamic_cast<const NewArrayExpr*>(node))
            {
                auto dimensions = nodes(item->dimensions, [&](const ArrayDimensionExpr& dimension)
                {
                    return '[' + expression(dimension.sizeExpr.get(), depth) + ']';
                }, "");
                auto element = writtenType(item->elementType.get());
                if (element == TypeId::Invalid)
                {
                    element = item->type;
                    for (std::size_t i = 0; i < item->dimensions.size(); ++i)
                        if (const auto found = ast.types.find(element); found != ast.types.end())
                            if (const auto* array = std::get_if<semantic::ArrayType>(&found->second))
                                element = array->component;
                }
                auto elementName = type(element);
                if (const auto bracket = elementName.find('['); bracket != std::string::npos)
                {
                    dimensions += elementName.substr(bracket);
                    elementName.resize(bracket);
                }
                std::string raw;
                int arguments = 0;
                for (const char ch : elementName)
                {
                    if (ch == '<') ++arguments;
                    else if (ch == '>') --arguments;
                    else if (!arguments) raw += ch;
                }
                auto result = "new " + raw + dimensions + expression(item->initializer.get(), depth);
                if (raw != elementName)
                    result = grouped('(' + type(item->type) + ") " + result);
                return result;
            }
            if (const auto* item = dynamic_cast<const ArrayInitializerExpr*>(node))
            {
                if (item->collectionConstructor && !item->collectionInsertion)
                    return "new " + className(item->collectionConstructor->owner) + "<>("
                        + nodes(item->elements, [&](const Expr& element) { return expression(&element, depth); }) + ')';
                if (item->collectionInsertion && item->collectionInsertion->name == u"put")
                {
                    std::string entries;
                    for (std::size_t i = 0; i < item->elements.size(); i += 2)
                        append(entries, '{' + expr(item->elements[i]) + ", " + expr(item->elements[i + 1]) + '}', ", ");
                    return '{' + entries + '}';
                }
                return '{' + nodes(item->elements, [&](const Expr& element) { return expression(&element, depth); }) + '}';
            }
            if (const auto* item = dynamic_cast<const ClassLiteralExpr*>(node))
                return type(writtenType(item->literalType.get())) + ".class";
            if (const auto* item = dynamic_cast<const CastExpr*>(node))
            {
                const auto bounds = nodes(item->additionalBounds, [&](const TypeNode& bound) { return " & " + type(bound.type); }, "");
                return grouped('(' + type(writtenType(item->castType.get(), item->type), false, true) + bounds + ") " + expr(item->value));
            }
            if (const auto* item = dynamic_cast<const ConversionExpr*>(node))
            {
                if (item->conversion == ast::ConversionKind::RequireNonNull)
                    return "java.util.Objects.requireNonNull(" + expr(item->value) + ')';
                if (item->conversion == ast::ConversionKind::Box)
                    return type(item->type) + ".valueOf(" + expr(item->value) + ')';
                if (item->conversion == ast::ConversionKind::Unbox)
                    return expr(item->value) + '.' + type(item->type) + "Value()";
                return grouped('(' + type(item->type, false, true) + ") " + expr(item->value));
            }
            if (const auto* item = dynamic_cast<const InstanceOfExpr*>(node))
                return grouped(expr(item->value) + " instanceof "
                    + (item->pattern ? pattern(*item->pattern, depth) : type(writtenType(item->testType.get()))));
            if (const auto* item = dynamic_cast<const SwitchExpr*>(node))
                return grouped(switchBody(*item, depth));

            if (const auto* item = dynamic_cast<const IntExpr*>(node))
                return literal(item->value);
            if (const auto* item = dynamic_cast<const LongExpr*>(node))
                return literal(item->value);
            if (const auto* item = dynamic_cast<const FloatExpr*>(node))
                return literal(item->value);
            if (const auto* item = dynamic_cast<const DoubleExpr*>(node))
                return literal(item->value);
            if (const auto* item = dynamic_cast<const CharExpr*>(node))
                return literal(item->value);
            if (const auto* item = dynamic_cast<const ShortExpr*>(node))
                return literal(item->value);
            if (const auto* item = dynamic_cast<const ByteExpr*>(node))
                return literal(item->value);
            if (const auto* item = dynamic_cast<const BooleanExpr*>(node))
                return literal(item->value);
            if (const auto* item = dynamic_cast<const StringExpr*>(node))
                return literal(item->value);
            return "/* unrepresentable expression @" + std::to_string(static_cast<std::uint32_t>(node->id)) + " */ null";
        }

        std::string Renderer::pattern(const Pattern& node, unsigned depth)
        {
            if (const auto* item = dynamic_cast<const TypePattern*>(&node))
                return type(writtenType(item->declaredType.get(), item->type)) + ' ' + simpleName(*item);
            if (const auto* item = dynamic_cast<const RecordPattern*>(&node))
                return type(writtenType(item->declaredType.get())) + '('
                    + nodes(item->components, [&](const Pattern& component) { return pattern(component, depth); }) + ')';
            return "_";
        }

        std::string Renderer::module(const ModuleDecl& node, unsigned depth)
        {
            const auto prefix = nodes(node.annotations, [&](const Annotation& ann) { return annotation(ann, depth) + '\n'; }, "");
            auto result = prefix + (node.isOpen ? "open module " : "module ") + simpleName(node) + " {\n";
            result += nodes(node.directives, [&](const ModuleDirective& directive)
            {
                auto head = indent(depth + 1);
                switch (directive.directiveType)
                {
                    case ast::ModuleDirectiveType::Requires:
                        head += "requires ";
                        if (directive.isStatic) head += "static ";
                        if (directive.isTransitive) head += "transitive ";
                        break;
                    case ast::ModuleDirectiveType::Exports: head += "exports "; break;
                    case ast::ModuleDirectiveType::Opens: head += "opens "; break;
                    case ast::ModuleDirectiveType::Uses: head += "uses "; break;
                    case ast::ModuleDirectiveType::Provides: head += "provides "; break;
                }
                head += identifier(EncodingTool::utf16ToUtf8(directive.name));
                if (!directive.targetNames.empty())
                    head += (directive.directiveType == ast::ModuleDirectiveType::Provides ? " with " : " to ")
                        + list(directive.targetNames, [](ustr_view target) { return EncodingTool::utf16ToUtf8(target); });
                return head + ";\n";
            }, "");
            return result + "}\n";
        }

        std::string Renderer::unit(const CompilationUnit& unit)
        {
            if (unit.moduleDecl)
                return module(*unit.moduleDecl, 0);
            std::string result;
            if (unit.package && !unit.package->qualifiedName.empty())
            {
                if (unit.packageDecl)
                    result += nodes(unit.packageDecl->annotations, [&](const Annotation& ann) { return annotation(ann, 0) + '\n'; }, "");
                result += "package " + EncodingTool::utf16ToUtf8(unit.package->qualifiedName) + ";\n\n";
            }
            result += nodes(unit.decls, [&](const Decl& node)
            {
                if (node.symbol && liftedTypes.contains(node.symbol->id))
                    return std::string{};
                return declaration(node, 0);
            }, "\n\n");
            return result + '\n';
        }
    }

    std::map<Path, std::string> JavaSourceRenderTool::render(const symbolic::SymbolicAST& ast)
    {
        Renderer renderer(ast);
        std::map<Path, std::string> result;
        for (const auto& [file, unit] : ast.units)
            result.emplace(file, renderer.unit(unit));
        return result;
    }

    std::map<const symbolic::MethodDecl*, std::string> JavaSourceRenderTool::renderMethodDeclarations(
        const symbolic::SymbolicAST& ast, std::span<const symbolic::MethodDecl* const> methods)
    {
        Renderer renderer(ast);
        std::map<const symbolic::MethodDecl*, std::string> result;
        for (const auto* method : methods)
            result.emplace(method, renderer.methodDeclaration(*method));
        return result;
    }
}
