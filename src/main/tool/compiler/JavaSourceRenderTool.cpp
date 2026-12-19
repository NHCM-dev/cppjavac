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

        const Node* child(const Node& node, std::string_view role)
        {
            for (const auto& item : node.children)
                if (item.role == role)
                    return &item;
            return nullptr;
        }

        template<class T>
        const T* property(const Node& node, std::string_view role)
        {
            for (const auto& item : node.properties)
                if (item.role == role)
                    return std::get_if<T>(&item.value);
            return nullptr;
        }

        bool flag(const Node& node, std::string_view role)
        {
            const auto* value = property<ConstantValue>(node, role);
            return value && std::holds_alternative<jboolean>(*value) && std::get<jboolean>(*value);
        }

        std::string text(const Node& node, std::string_view role)
        {
            const auto* value = property<ConstantValue>(node, role);
            if (const auto* string = value ? std::get_if<ustr>(value) : nullptr)
                return EncodingTool::utf16ToUtf8(*string);
            return {};
        }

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

        template<class Render>
        std::string members(const Node& node, std::string_view role, Render render, std::string_view separator = ", ",
            std::size_t skip = 0)
        {
            return list(node.children, [&](const Node& item) -> std::string
            {
                if (item.role != role)
                    return {};
                if (skip)
                {
                    --skip;
                    return {};
                }
                return render(item);
            }, separator);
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

        struct EnumBody
        {
            std::unordered_map<SymbolId, const Node*> constants;
            std::unordered_set<SymbolId> subclasses;
        };

        class Renderer
        {
        public:
            explicit Renderer(const SymbolicAST& ast);
            std::string unit(const CompilationUnit& unit);

        private:
            const SymbolicAST& ast;
            std::unordered_map<SymbolId, const Node*> classes;
            std::unordered_set<SymbolId> topLevel;
            std::unordered_set<SymbolId> liftedTypes;
            std::unordered_map<SymbolId, std::vector<const Node*>> liftedClasses;
            std::unordered_map<NodeId, const Node*> nodes;
            std::unordered_set<NodeId> sharedInitializers;
            std::unordered_map<SymbolId, const Node*> interfaceInitializers;
            SymbolId owner = SymbolId::Invalid;

            void index(const Node& node, bool top);
            const Symbol* symbol(SymbolId id) const;
            std::string simpleName(const Node& node) const;
            std::string className(SymbolId id, bool qualified = true) const;
            std::string type(TypeId id, bool argument = false, bool intersection = false) const;
            TypeId writtenType(const Node& node, std::string_view role, TypeId fallback = TypeId::Invalid) const;
            std::string modifiers(const Node& node, unsigned depth, bool omitStatic = false);
            std::string annotation(const Node& node, unsigned depth);
            std::string parameter(const Node& node, unsigned depth, bool varargs = false);
            std::string variables(const Node& node, unsigned depth, bool initializer = true);
            std::string declaration(const Node& node, unsigned depth);
            std::string classDecl(const Node& node, unsigned depth);
            std::string callable(const Node& node, unsigned depth);
            EnumBody enumBody(const Node& node) const;
            bool omitEnumMember(const Node& node, const semantic::TypeSymbol& symbol, const EnumBody& body) const;
            bool enumSetup(const Node& node) const;
            std::string block(const Node* node, unsigned depth, bool enumConstructor = false, bool enumInitializer = false,
                bool constructor = false);
            std::string statement(const Node& node, unsigned depth);
            std::string branch(const Node* node, unsigned depth);
            std::string switchBody(const Node& node, unsigned depth);
            std::string expression(const Node* node, unsigned depth, bool nested = false);
            std::string update(const Node& node, unsigned depth);
            std::string assignmentTarget(const Node* node, unsigned depth);
            std::string module(const Node& node, unsigned depth);
        };

        Renderer::Renderer(const SymbolicAST& ast) : ast(ast)
        {
            for (const auto& [file, unit] : ast.units)
                index(unit.tree, false);
        }

        void Renderer::index(const Node& node, bool top)
        {
            nodes.emplace(node.id, &node);
            if (node.kind == NodeKind::InstanceInitStatement)
                sharedInitializers.insert(node.flowTarget);
            if (node.kind == NodeKind::InterfaceDecl || node.kind == NodeKind::AnnotationDecl)
                for (const auto& item : node.children)
                {
                    const auto* body = item.kind == NodeKind::InitializerDecl && flag(item, "Static") ? child(item, "Body") : nullptr;
                    if (!body)
                        continue;
                    for (const auto& step : body->children)
                    {
                        const auto* operation = child(step, "Expression");
                        const auto* left = operation ? child(*operation, "Left") : nullptr;
                        const auto* right = operation ? child(*operation, "Right") : nullptr;
                        if (left && right)
                        {
                            const auto* field = symbol(left->reference);
                            if (field && field->owner == node.declaration)
                                interfaceInitializers.try_emplace(left->reference, right);
                        }
                    }
                }
            if (node.kind == NodeKind::ClassDecl || node.kind == NodeKind::EnumDecl || node.kind == NodeKind::RecordDecl
                || node.kind == NodeKind::InterfaceDecl || node.kind == NodeKind::AnnotationDecl)
            {
                classes.emplace(node.declaration, &node);
                if (top)
                {
                    const auto* record = symbol(node.declaration);
                    const auto* enclosing = record ? symbol(record->owner) : nullptr;
                    if (enclosing && std::holds_alternative<semantic::TypeSymbol>(enclosing->data))
                    {
                        liftedClasses[record->owner].push_back(&node);
                        liftedTypes.insert(node.declaration);
                    }
                    else
                        topLevel.insert(node.declaration);
                }
            }
            for (const auto& item : node.children)
                index(item, node.kind == NodeKind::CompilationUnit);
        }

        const Symbol* Renderer::symbol(SymbolId id) const
        {
            const auto found = ast.symbols.find(id);
            return found == ast.symbols.end() ? nullptr : &found->second;
        }

        std::string Renderer::simpleName(const Node& node) const
        {
            const auto id = node.declaration == SymbolId::Invalid ? node.reference : node.declaration;
            const auto* record = symbol(id);
            auto name = identifier(record ? EncodingTool::utf16ToUtf8(record->name) : text(node, "Name"));
            if (record && record->name.starts_with(u"cppjavac-"))
                if (const auto* variable = std::get_if<semantic::VariableSymbol>(&record->data);
                    variable && (variable->kind == semantic::VariableKind::Local
                        || variable->kind == semantic::VariableKind::CatchParameter))
                    name += '$' + std::to_string(static_cast<std::uint32_t>(id));
            return name;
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
                    if (item.enclosingType != TypeId::Invalid && !topLevel.contains(item.declaration)
                        && !ast.enclosingClasses.contains(item.declaration))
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

        TypeId Renderer::writtenType(const Node& node, std::string_view role, TypeId fallback) const
        {
            const auto* written = child(node, role);
            return written && written->type != TypeId::Invalid ? written->type : fallback;
        }

        std::string Renderer::annotation(const Node& node, unsigned depth)
        {
            auto name = node.reference == SymbolId::Invalid ? simpleName(node) : className(node.reference);
            auto args = members(node, "Arguments", [&](const Node& item)
            {
                auto val = expression(child(item, "Value"), depth);
                auto key = simpleName(item);
                return key.empty() ? val : key + " = " + val;
            });
            return '@' + name + (args.empty() ? "" : '(' + args + ')');
        }

        std::string Renderer::modifiers(const Node& node, unsigned depth, bool omitStatic)
        {
            auto result = members(node, "Modifiers", [&](const Node& item) -> std::string
            {
                if (const auto* annot = child(item, "Annotation"))
                    return annotation(*annot, depth);
                if (const auto* keyword = property<FlagType>(item, "Keyword"))
                {
                    if (omitStatic && *keyword == FlagType::Static)
                        return {};
                    if (*keyword == FlagType::Private && node.kind == NodeKind::FieldDecl)
                        if (const auto* field = child(node, "Declarators"); field && interfaceInitializers.contains(field->declaration))
                            return {};
                    return std::string(render::enumName(*keyword));
                }
                return {};
            }, " ");
            return result.empty() ? result : result + ' ';
        }

        std::string Renderer::parameter(const Node& node, unsigned depth, bool varargs)
        {
            auto name = simpleName(node);
            auto declaredType = type(node.type == TypeId::Invalid ? writtenType(node, "Type") : node.type);
            if ((varargs || child(node, "Varargs")) && declaredType.ends_with("[]"))
                declaredType.replace(declaredType.size() - 2, 2, "...");
            return modifiers(node, depth) + declaredType + ' ' + name;
        }

        std::string Renderer::variables(const Node& node, unsigned depth, bool initializer)
        {
            const auto* first = child(node, "Declarators");
            if (!first)
                return {};
            auto result = modifiers(node, depth) + type(writtenType(node, "Type", first->type)) + ' ';
            result += members(node, "Declarators", [&](const Node& item)
            {
                auto name = simpleName(item);
                for (const auto& dimension : item.children)
                    if (dimension.role == "Dimensions")
                        name += "[]";
                const auto* initial = initializer ? child(item, "Initializer") : nullptr;
                if (initializer && !initial)
                    if (const auto found = interfaceInitializers.find(item.declaration); found != interfaceInitializers.end())
                        initial = found->second;
                if (initial)
                    name += " = " + expression(initial, depth);
                return name;
            });
            return result;
        }

        bool Renderer::enumSetup(const Node& node) const
        {
            const auto* operation = child(node, "Expression");
            const auto* left = operation ? child(*operation, "Left") : nullptr;
            const auto* field = left ? symbol(left->reference) : nullptr;
            const auto* variable = field ? std::get_if<semantic::VariableSymbol>(&field->data) : nullptr;
            return variable && field->owner == owner && (variable->kind == semantic::VariableKind::EnumConstant
                || field->name == generated::ENUM_VALUES);
        }

        EnumBody Renderer::enumBody(const Node& node) const
        {
            EnumBody result;
            for (const auto& item : node.children)
            {
                if (item.kind != NodeKind::InitializerDecl || !flag(item, "Static"))
                    continue;
                const auto* body = child(item, "Body");
                if (!body)
                    continue;
                for (const auto& step : body->children)
                {
                    if (!enumSetup(step))
                        continue;
                    const auto& assignment = *child(step, "Expression");
                    const auto* created = child(assignment, "Right");
                    if (!created || created->kind != NodeKind::NewExpr)
                        continue;
                    const auto target = child(assignment, "Left")->reference;
                    result.constants.emplace(target, created);
                    if (const auto* ctor = symbol(created->reference); ctor && ctor->owner != owner)
                        result.subclasses.insert(ctor->owner);
                }
            }
            return result;
        }

        bool Renderer::omitEnumMember(const Node& node, const semantic::TypeSymbol& symbol, const EnumBody& body) const
        {
            if (body.subclasses.contains(node.declaration) || node.declaration == symbol.enumValuesMethod
                || node.declaration == symbol.enumValueOfMethod)
                return true;
            if (const auto* field = child(node, "Declarators"))
            {
                if (body.constants.contains(field->declaration) || ast.symbols.at(field->declaration).name == generated::ENUM_VALUES)
                    return true;
            }
            const auto* first = child(node, "Parameters");
            return node.kind == NodeKind::ConstructorDecl && first
                && ast.symbols.at(first->declaration).name == generated::ENUM_BRIDGE;
        }

        std::string Renderer::classDecl(const Node& node, unsigned depth)
        {
            const auto previous = owner;
            owner = node.declaration;
            const auto& classInfo = std::get<semantic::TypeSymbol>(ast.symbols.at(owner).data);
            const auto pad = indent(depth);
            const bool top = topLevel.contains(owner);
            auto head = modifiers(node, depth, top);
            if (!top && head.find("static ") == std::string::npos)
            {
                const auto enclosing = ast.enclosingClasses.find(owner);
                if ((enclosing != ast.enclosingClasses.end() && enclosing->second.outerField != SymbolId::Invalid)
                    || liftedTypes.contains(owner))
                    head += "static ";
            }
            switch (node.kind)
            {
                case NodeKind::InterfaceDecl: head += "interface "; break;
                case NodeKind::AnnotationDecl: head += "@interface "; break;
                case NodeKind::EnumDecl: head += "enum "; break;
                case NodeKind::RecordDecl: head += "record "; break;
                default: head += "class "; break;
            }
            head += className(owner, false);
            const auto generics = members(node, "Type parameters", [&](const Node& item) { return declaration(item, 0); });
            if (!generics.empty())
                head += '<' + generics + '>';
            if (node.kind == NodeKind::RecordDecl)
                head += '(' + members(node, "Components", [&](const Node& item) { return parameter(item, depth); }) + ')';
            if (node.kind == NodeKind::ClassDecl && classInfo.superclass != TypeId::Invalid
                && type(classInfo.superclass) != "java.lang.Object")
                head += " extends " + type(classInfo.superclass);
            if (!classInfo.interfaces.empty() && node.kind != NodeKind::AnnotationDecl)
            {
                head += node.kind == NodeKind::InterfaceDecl ? " extends " : " implements ";
                head += list(classInfo.interfaces, [&](TypeId id) { return type(id); });
            }
            auto permits = members(node, "Permits", [&](const Node& item) { return type(item.type); });
            if (!permits.empty())
                head += " permits " + permits;

            const bool enumeration = node.kind == NodeKind::EnumDecl;
            const auto enumerationBody = enumeration ? enumBody(node) : EnumBody{};
            std::string content;
            if (enumeration)
            {
                auto constants = list(classInfo.enumConstants, [&](SymbolId id)
                {
                    auto result = indent(depth + 1) + identifier(EncodingTool::utf16ToUtf8(ast.symbols.at(id).name));
                    if (const auto found = enumerationBody.constants.find(id); found != enumerationBody.constants.end())
                    {
                        const auto& created = *found->second;
                        auto arguments = members(created, "Arguments", [&](const Node& arg) { return expression(&arg, depth + 1); },
                            ", ", 2);
                        if (!arguments.empty())
                            result += '(' + arguments + ')';
                        if (const auto* ctor = symbol(created.reference); ctor && enumerationBody.subclasses.contains(ctor->owner))
                        {
                            const auto enumOwner = owner;
                            owner = ctor->owner;
                            result += " {\n" + members(*classes.at(owner), "Members", [&](const Node& item)
                            {
                                return item.kind == NodeKind::ConstructorDecl ? "" : declaration(item, depth + 2);
                            }, "\n\n") + '\n' + indent(depth + 1) + '}';
                            owner = enumOwner;
                        }
                    }
                    return result;
                }, ",\n");
                content = (constants.empty() ? indent(depth + 1) : constants) + ';';
            }
            append(content, members(node, "Members", [&](const Node& item)
            {
                if (enumeration && omitEnumMember(item, classInfo, enumerationBody))
                    return std::string{};
                return declaration(item, depth + 1);
            }, "\n\n"), "\n\n");
            if (const auto lifted = liftedClasses.find(owner); lifted != liftedClasses.end())
                append(content, list(lifted->second, [&](const Node* item) { return declaration(*item, depth + 1); }, "\n\n"), "\n\n");
            owner = previous;
            return pad + head + " {\n" + (content.empty() ? "" : content + '\n') + pad + '}';
        }

        std::string Renderer::callable(const Node& node, unsigned depth)
        {
            const bool constructor = node.kind == NodeKind::ConstructorDecl;
            const auto* record = symbol(node.declaration);
            const auto* method = record ? std::get_if<semantic::ExecutableSymbol>(&record->data) : nullptr;
            const auto pad = indent(depth);
            if (method && method->isBridge)
                return pad + "// Erasure bridge: " + simpleName(node) + '('
                    + members(node, "Parameters", [&](const Node& item) { return parameter(item, depth); }) + ')';
            const bool enumeration = constructor && classes.contains(owner) && classes.at(owner)->kind == NodeKind::EnumDecl;
            const std::size_t skip = enumeration && child(node, "Parameters") ? 2 : 0;
            auto result = pad + modifiers(node, depth);
            const auto generics = members(node, "Type parameters", [&](const Node& item) { return declaration(item, 0); });
            if (!generics.empty())
                result += '<' + generics + "> ";
            if (!constructor)
                result += type(node.type == TypeId::Invalid ? writtenType(node, "Returns") : node.type) + ' ';
            result += constructor ? className(owner, false) : simpleName(node);
            if (!flag(node, "Compact"))
                result += '(' + members(node, "Parameters", [&](const Node& item)
                {
                    const bool varargs = method && method->isVarargs && !method->parameters.empty()
                        && method->parameters.back() == item.declaration;
                    return parameter(item, depth, varargs);
                }, ", ", skip) + ')';
            if (method && !method->thrownTypes.empty())
                result += " throws " + list(method->thrownTypes, [&](TypeId id) { return type(id); });
            if (const auto* value = child(node, "Default value"))
                result += " default " + expression(value, depth);
            if (const auto* body = child(node, "Body"))
                return result + ' ' + block(body, depth, enumeration, false, constructor);
            return result + ';';
        }

        std::string Renderer::declaration(const Node& node, unsigned depth)
        {
            const auto pad = indent(depth);
            switch (node.kind)
            {
                case NodeKind::ClassDecl:
                case NodeKind::InterfaceDecl:
                case NodeKind::AnnotationDecl:
                case NodeKind::EnumDecl:
                case NodeKind::RecordDecl:
                    return classDecl(node, depth);
                case NodeKind::MethodDecl:
                case NodeKind::ConstructorDecl:
                    return callable(node, depth);
                case NodeKind::FieldDecl:
                case NodeKind::VariableDecl:
                    return pad + variables(node, depth) + ';';
                case NodeKind::InitializerDecl:
                {
                    const bool stat = flag(node, "Static");
                    const auto* body = child(node, "Body");
                    if (!stat && body && sharedInitializers.contains(body->id))
                        return {}; // InstanceInitStatement expands the shared body at each constructor's insertion point.
                    const auto kind = classes.at(owner)->kind;
                    if (kind == NodeKind::InterfaceDecl || kind == NodeKind::AnnotationDecl)
                        return {}; // Java requires static interface field initialization at the declaration.
                    const bool enumeration = kind == NodeKind::EnumDecl;
                    const auto rendered = block(body, depth, false, enumeration);
                    return rendered == "{}" ? "" : pad + (stat ? "static " : "") + rendered;
                }
                case NodeKind::GenericParameter:
                {
                    auto bounds = members(node, "Bounds", [&](const Node& item) { return type(item.type); }, " & ");
                    return simpleName(node) + (bounds.empty() ? "" : " extends " + bounds);
                }
                case NodeKind::EmptyDecl:
                    return {};
                default:
                    return pad + "// Unrepresentable declaration @" + std::to_string(static_cast<std::uint32_t>(node.id));
            }
        }

        std::string Renderer::block(const Node* node, unsigned depth, bool enumConstructor, bool enumInitializer, bool constructor)
        {
            if (!node)
                return "{}";
            std::string firstCall;
            auto contents = members(*node, "Statements", [&](const Node& item)
            {
                if (enumInitializer && enumSetup(item))
                    return std::string{};
                if (constructor && item.kind == NodeKind::ConstructorCallStatement)
                {
                    if (enumConstructor && flag(item, "Super"))
                        return std::string{};
                    firstCall = enumConstructor ? indent(depth + 1) + "this(" + members(item, "Arguments",
                        [&](const Node& arg) { return expression(&arg, depth + 1); }, ", ", 2) + ");"
                        : statement(item, depth + 1);
                    return std::string{};
                }
                return statement(item, depth + 1);
            }, "\n");
            append(firstCall, std::move(contents), "\n");
            return firstCall.empty() ? "{}" : "{\n" + firstCall + '\n' + indent(depth) + '}';
        }

        std::string Renderer::branch(const Node* node, unsigned depth)
        {
            if (!node)
                return "{}";
            if (node->kind == NodeKind::BlockStatement)
                return block(node, depth);
            return "{\n" + statement(*node, depth + 1) + '\n' + indent(depth) + '}';
        }

        std::string Renderer::switchBody(const Node& node, unsigned depth)
        {
            auto body = members(node, "Cases", [&](const Node& arm)
            {
                const auto* value = child(arm, "Rule expr");
                const auto* rule = child(arm, "Rule statement");
                auto labels = members(arm, "Labels", [&](const Node& label)
                {
                    std::string head = members(label, "Values", [&](const Node& item) { return expression(&item, depth + 1); });
                    append(head, members(label, "Patterns", [&](const Node& item) { return expression(&item, depth + 1); }), ", ");
                    if (flag(label, "Default"))
                        append(head, "default", ", ");
                    if (head != "default")
                        head = "case " + head;
                    if (const auto* guard = child(label, "Guard"))
                        head += " when " + expression(guard, depth + 1);
                    return indent(depth + 1) + head + (value || rule ? " -> " : ":");
                }, "\n");
                if (value)
                    return labels + expression(value, depth + 1) + ';';
                if (rule)
                {
                    if (rule->kind == NodeKind::ThrowStatement || rule->kind == NodeKind::ExprStatement)
                        return labels + statement(*rule, depth + 1).substr(indent(depth + 1).size());
                    return labels + branch(rule, depth + 1);
                }
                append(labels, members(arm, "Statements", [&](const Node& item)
                {
                    return statement(item, depth + 2);
                }, "\n"), "\n");
                return labels;
            }, "\n");
            return "switch (" + expression(child(node, "Selector"), depth) + ") {\n" + body + '\n' + indent(depth) + '}';
        }

        std::string Renderer::statement(const Node& node, unsigned depth)
        {
            const auto pad = indent(depth);
            const auto expr = [&](std::string_view role) { return expression(child(node, role), depth); };
            const auto branchFor = [&](std::string_view role) { return branch(child(node, role), depth); };
            switch (node.kind)
            {
                case NodeKind::BlockStatement:
                    return pad + block(&node, depth);
                case NodeKind::DeclStatement:
                    if (const auto* declared = child(node, "Declaration"))
                        return declaration(*declared, depth);
                    return pad + ';';
                case NodeKind::ExprStatement:
                    if (const auto* value = child(node, "Expression"); value && value->kind == NodeKind::ConversionExpr)
                        return pad + type(value->type) + " cppjavac$discarded$"
                            + std::to_string(static_cast<std::uint32_t>(value->id)) + " = " + expr("Expression") + ';';
                    return pad + expr("Expression") + ';';
                case NodeKind::EmptyStatement:
                    return pad + ';';
                case NodeKind::ReturnStatement:
                    return pad + "return" + (child(node, "Value") ? ' ' + expr("Value") : "") + ';';
                case NodeKind::ThrowStatement:
                    return pad + "throw " + expr("Value") + ';';
                case NodeKind::YieldStatement:
                    return pad + "yield " + expr("Value") + ';';
                case NodeKind::ConstructorCallStatement:
                {
                    auto qualifier = expr("Qualifier");
                    if (!qualifier.empty())
                        qualifier += '.';
                    return pad + qualifier + (flag(node, "Super") ? "super(" : "this(")
                        + members(node, "Arguments", [&](const Node& item) { return expression(&item, depth); }) + ");";
                }
                case NodeKind::InstanceInitStatement:
                {
                    const auto found = nodes.find(node.flowTarget);
                    return found != nodes.end() ? pad + block(found->second, depth) : pad + "// Missing instance initializer";
                }
                case NodeKind::IfStatement:
                {
                    auto result = pad + "if (" + expr("Condition") + ") " + branchFor("Then branch");
                    if (child(node, "Else branch"))
                        result += " else " + branchFor("Else branch");
                    return result;
                }
                case NodeKind::WhileStatement:
                    return pad + "while (" + expr("Condition") + ") " + branchFor("Body");
                case NodeKind::DoWhileStatement:
                    return pad + "do " + branchFor("Body") + " while (" + expr("Condition") + ");";
                case NodeKind::ForStatement:
                {
                    auto initializer = members(node, "Initializers", [&](const Node& item) { return expression(&item, depth); });
                    if (const auto* declaration = child(node, "Initializer declaration"))
                        initializer = variables(*declaration, depth);
                    return pad + "for (" + initializer + "; " + expr("Condition") + "; "
                        + members(node, "Updates", [&](const Node& item) { return expression(&item, depth); }) + ") " + branchFor("Body");
                }
                case NodeKind::LabeledStatement:
                    if (const auto* body = child(node, "Statement"))
                        return pad + identifier(text(node, "Label")) + ": " + statement(*body, depth).substr(pad.size());
                    return pad + ';';
                case NodeKind::BreakStatement:
                case NodeKind::ContinueStatement:
                {
                    auto label = identifier(text(node, "Label"));
                    return pad + (node.kind == NodeKind::BreakStatement ? "break" : "continue")
                        + (label.empty() ? "" : ' ' + label) + ';';
                }
                case NodeKind::GotoStatement:
                    return pad + "/* goto " + identifier(text(node, "Label")) + " */;";
                case NodeKind::SynchronizedStatement:
                    return pad + "synchronized (" + expr("Monitor") + ") " + branchFor("Body");
                case NodeKind::TryStatement:
                {
                    auto result = pad + "try " + branchFor("Try body");
                    result += members(node, "Catches", [&](const Node& item)
                    {
                        auto types = members(item, "Exception types", [&](const Node& option) { return type(option.type); }, " | ");
                        if (types.empty())
                            types = type(item.type);
                        return " catch (" + modifiers(item, depth) + types + ' ' + simpleName(item) + ") "
                            + branch(child(item, "Body"), depth);
                    }, "");
                    if (child(node, "Finally"))
                        result += " finally " + branchFor("Finally");
                    return result;
                }
                case NodeKind::SwitchStatement:
                    return pad + switchBody(node, depth);
                default:
                    return pad + "// Unrepresentable statement @" + std::to_string(static_cast<std::uint32_t>(node.id));
            }
        }

        const Node* unconverted(const Node* node)
        {
            while (node && (node->kind == NodeKind::ConversionExpr || node->kind == NodeKind::ParenExpr))
                node = child(*node, node->kind == NodeKind::ParenExpr ? "Expression" : "Value");
            return node;
        }

        std::string Renderer::assignmentTarget(const Node* node, unsigned depth)
        {
            if (node && node->kind == NodeKind::MemberAccessExpr)
            {
                const auto* receiver = child(*node, "Receiver");
                const auto* field = symbol(node->reference);
                if (receiver && receiver->kind == NodeKind::TypeReference && field && field->owner == owner
                    && std::ranges::find(field->modifiers, FlagType::Final) != field->modifiers.end())
                    return simpleName(*node);
            }
            return expression(node, depth, true);
        }

        std::string Renderer::update(const Node& node, unsigned depth)
        {
            const auto target = assignmentTarget(child(node, "Target"), depth);
            const auto* value = unconverted(child(node, "Value"));
            if (value)
            {
                const auto* left = unconverted(child(*value, "Left"));
                const auto* right = child(*value, "Right");
                const auto* operation = value->properties.empty() ? nullptr : &value->properties.front().value;
                if (left && left->kind == NodeKind::UpdateValueExpr && left->flowTarget == node.id && right && operation)
                {
                    const auto op = std::visit([]<class T>(T item) -> std::string_view
                    {
                        if constexpr (std::is_same_v<T, ast::ArithmeticOp> || std::is_same_v<T, ast::BitwiseOp>
                            || std::is_same_v<T, ast::ShiftOp>)
                            return render::enumName(item);
                        else
                            return {};
                    }, *operation);
                    const auto* rhs = unconverted(right);
                    const auto* constant = rhs ? property<ConstantValue>(*rhs, "Value") : nullptr;
                    const auto* number = constant ? std::get_if<jint>(constant) : nullptr;
                    const bool old = flag(node, "Returns original value");
                    if ((op == "+" || op == "-") && number && *number == 1 && (old || node.type == left->type))
                    {
                        const auto token = op == "+" ? "++" : "--";
                        return old ? target + token : token + target;
                    }
                    if (!old && !op.empty())
                        return target + ' ' + std::string(op) + "= " + expression(right, depth, true);
                }
                // String += lowers to a helper call whose first array element is the old value.
                if (value->kind == NodeKind::CallExpr)
                {
                    const auto* array = child(*value, "Arguments");
                    const auto* initial = array ? child(*array, "Initializer") : nullptr;
                    const auto* first = initial ? unconverted(child(*initial, "Elements")) : nullptr;
                    if (first && first->kind == NodeKind::UpdateValueExpr && first->flowTarget == node.id)
                    {
                        auto rhs = members(*initial, "Elements", [&](const Node& item) { return expression(&item, depth, true); },
                            " + ", 1);
                        if (!rhs.empty())
                            return target + " += \"\" + " + rhs;
                    }
                }
            }
            return target + " = /* unrepresentable update @" + std::to_string(static_cast<std::uint32_t>(node.id)) + " */ " + target;
        }

        std::string Renderer::expression(const Node* node, unsigned depth, bool nested)
        {
            if (!node)
                return {};
            const auto expr = [&](std::string_view role) { return expression(child(*node, role), depth, true); };
            const auto grouped = [&](std::string value) { return nested ? '(' + value + ')' : value; };
            const auto args = [&]
            {
                return members(*node, "Arguments", [&](const Node& item) { return expression(&item, depth); });
            };
            const auto op = [&]() -> std::string
            {
                for (const auto& prop : node->properties)
                    if (prop.role == "Operator")
                        return std::visit([]<class T>(T item) -> std::string
                        {
                            if constexpr (std::is_enum_v<T>)
                                return std::string(render::enumName(item));
                            else
                                return {};
                        }, prop.value);
                return {};
            };
            switch (node->kind)
            {
                case NodeKind::NameExpr:
                    if (const auto* record = symbol(node->reference); record && record->owner != owner && symbol(record->owner)
                        && std::holds_alternative<semantic::TypeSymbol>(ast.symbols.at(record->owner).data)
                        && std::ranges::find(record->modifiers, FlagType::Static) != record->modifiers.end())
                        return className(record->owner) + '.' + simpleName(*node);
                    return simpleName(*node);
                case NodeKind::TypeReference:
                    return className(node->reference);
                case NodeKind::MemberAccessExpr:
                    return expr("Receiver") + '.' + simpleName(*node);
                case NodeKind::ArrayLength:
                    return expr("Receiver") + ".length";
                case NodeKind::ArrayAccessExpr:
                    return expr("Array expr") + '[' + expression(child(*node, "Index expr"), depth) + ']';
                case NodeKind::ThisExpr:
                    return "this";
                case NodeKind::SuperExpr:
                {
                    auto qualifier = identifier(text(*node, "Qualifier"));
                    return qualifier.empty() ? "super" : qualifier + ".super";
                }
                case NodeKind::NullExpr:
                    return "null";
                case NodeKind::Annotation:
                    return annotation(*node, depth);
                case NodeKind::ParenExpr:
                    return '(' + expression(child(*node, "Expression"), depth) + ')';
                case NodeKind::ArithmeticExpr:
                case NodeKind::BitwiseExpr:
                case NodeKind::CompareExpr:
                case NodeKind::LogicalExpr:
                case NodeKind::ShiftExpr:
                    return grouped(expr("Left") + ' ' + op() + ' ' + expr("Right"));
                case NodeKind::AssignExpr:
                {
                    const auto* right = child(*node, "Right");
                    auto value = expr("Right");
                    if (right && right->kind == NodeKind::ArrayInitializerExpr)
                        value = "new " + type(right->type) + value;
                    return grouped(assignmentTarget(child(*node, "Left"), depth) + ' ' + op() + ' ' + value);
                }
                case NodeKind::UnaryExpr:
                    return grouped(op() + ' ' + expr("Operand"));
                case NodeKind::UpdateExpr:
                    return grouped(update(*node, depth));
                case NodeKind::ConditionalExpr:
                    return grouped(expr("Condition") + " ? " + expr("When true") + " : " + expr("When false"));
                case NodeKind::CallExpr:
                    return expr("Callee") + '(' + args() + ')';
                case NodeKind::NewExpr:
                {
                    const auto qualifier = expr("Qualifier");
                    auto name = type(writtenType(*node, "Type", node->type));
                    if (!qualifier.empty())
                        if (const auto* ctor = symbol(node->reference))
                            name = className(ctor->owner, false);
                    return (qualifier.empty() ? "" : qualifier + '.') + "new " + name + '(' + args() + ')';
                }
                case NodeKind::NewArrayExpr:
                {
                    auto dimensions = members(*node, "Dimensions", [&](const Node& item)
                    {
                        return '[' + expression(child(item, "Size"), depth) + ']';
                    }, "");
                    auto element = writtenType(*node, "Element type");
                    if (element == TypeId::Invalid)
                    {
                        element = node->type;
                        for (const auto& item : node->children)
                            if (item.role == "Dimensions")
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
                    auto result = "new " + raw + dimensions + expr("Initializer");
                    if (raw != elementName)
                        result = grouped('(' + type(node->type) + ") " + result);
                    return result;
                }
                case NodeKind::ArrayInitializerExpr:
                    return '{' + members(*node, "Elements", [&](const Node& item) { return expression(&item, depth); }) + '}';
                case NodeKind::ClassLiteralExpr:
                    return type(writtenType(*node, "Type")) + ".class";
                case NodeKind::CastExpr:
                {
                    auto bounds = members(*node, "Additional bounds", [&](const Node& item)
                    {
                        return " & " + type(item.type);
                    }, "");
                    return grouped('(' + type(writtenType(*node, "Cast type", node->type), false, true) + bounds + ") " + expr("Value"));
                }
                case NodeKind::ConversionExpr:
                {
                    const auto* kind = property<ast::ConversionKind>(*node, "Conversion");
                    if (kind && *kind == ast::ConversionKind::RequireNonNull)
                        return "java.util.Objects.requireNonNull(" + expr("Value") + ')';
                    if (kind && *kind == ast::ConversionKind::Box)
                        return type(node->type) + ".valueOf(" + expr("Value") + ')';
                    if (kind && *kind == ast::ConversionKind::Unbox)
                        return expr("Value") + '.' + type(node->type) + "Value()";
                    return grouped('(' + type(node->type, false, true) + ") " + expr("Value"));
                }
                case NodeKind::InstanceOfExpr:
                {
                    const auto* pattern = child(*node, "Pattern");
                    return grouped(expr("Value") + " instanceof "
                        + (pattern ? expression(pattern, depth) : type(writtenType(*node, "Test type"))));
                }
                case NodeKind::TypePattern:
                    return type(writtenType(*node, "Type", node->type)) + ' ' + simpleName(*node);
                case NodeKind::RecordPattern:
                    return type(writtenType(*node, "Type", node->type)) + '('
                        + members(*node, "Components", [&](const Node& item) { return expression(&item, depth); }) + ')';
                case NodeKind::UnnamedPattern:
                    return "_";
                case NodeKind::SwitchExpr:
                    return grouped(switchBody(*node, depth));
                default:
                    if (const auto* value = property<ConstantValue>(*node, "Value"))
                        return literal(*value);
                    return "/* unrepresentable expression @" + std::to_string(static_cast<std::uint32_t>(node->id)) + " */ null";
            }
        }

        std::string Renderer::module(const Node& node, unsigned depth)
        {
            const auto prefix = members(node, "Annotations", [&](const Node& ann) { return annotation(ann, depth) + '\n'; }, "");
            auto result = prefix + (flag(node, "Open") ? "open module " : "module ") + simpleName(node) + " {\n";
            result += members(node, "Directives", [&](const Node& directive)
            {
                const auto* kind = property<ast::ModuleDirectiveType>(directive, "Kind");
                auto head = indent(depth + 1);
                switch (kind ? *kind : ast::ModuleDirectiveType::Requires)
                {
                    case ast::ModuleDirectiveType::Requires:
                        head += "requires ";
                        if (flag(directive, "Static")) head += "static ";
                        if (flag(directive, "Transitive")) head += "transitive ";
                        break;
                    case ast::ModuleDirectiveType::Exports: head += "exports "; break;
                    case ast::ModuleDirectiveType::Opens: head += "opens "; break;
                    case ast::ModuleDirectiveType::Uses: head += "uses "; break;
                    case ast::ModuleDirectiveType::Provides: head += "provides "; break;
                }
                head += simpleName(directive);
                std::string targets;
                for (const auto& property : directive.properties)
                    if (property.role == "Target names")
                        append(targets, EncodingTool::utf16ToUtf8(std::get<ustr>(std::get<ConstantValue>(property.value))), ", ");
                if (!targets.empty())
                    head += (kind && *kind == ast::ModuleDirectiveType::Provides ? " with " : " to ") + targets;
                return head + ";\n";
            }, "");
            return result + "}\n";
        }

        std::string Renderer::unit(const CompilationUnit& unit)
        {
            if (const auto* descriptor = child(unit.tree, "Module"))
                return module(*descriptor, 0);
            std::string result;
            if (const auto* package = symbol(unit.package); package && !package->qualifiedName.empty())
            {
                if (const auto* pkg = child(unit.tree, "Package"))
                    result += members(*pkg, "Annotations", [&](const Node& ann) { return annotation(ann, 0) + '\n'; }, "");
                result += "package " + EncodingTool::utf16ToUtf8(package->qualifiedName) + ";\n\n";
            }
            result += members(unit.tree, "Declarations", [&](const Node& node)
            {
                if (classes.contains(node.declaration) && !topLevel.contains(node.declaration))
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
}
