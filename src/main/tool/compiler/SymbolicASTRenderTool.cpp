#include "SymbolicASTRenderTool.h"

#include <charconv>

#include "RenderASTNames.h"
#include "RenderText.h"

namespace
{
    using namespace javac;
    using namespace javac::symbolic;
    using semantic::TypeId;
    using semantic::SymbolId;

    std::string_view dispatchName(Dispatch dispatch)
    {
        switch (dispatch)
        {
            case Dispatch::Static: return "static";
            case Dispatch::Virtual: return "virtual";
            case Dispatch::Interface: return "interface";
            case Dispatch::Special: return "special";
            case Dispatch::ArrayConstructor: return "array constructor";
        }
        return "unknown";
    }

    std::string constantText(const ConstantValue& constant)
    {
        return std::visit([]<class T>(const T& value) -> std::string
        {
            if constexpr (std::is_same_v<T, ustr>)
                return render::quoteUtf16(value);
            else if constexpr (std::is_same_v<T, jchar>)
                return render::quoteUtf16(ustr_view(&value, 1), '\'');
            else if constexpr (std::is_same_v<T, jboolean>)
                return value ? "true" : "false";
            else if constexpr (std::is_floating_point_v<T>)
            {
                char buffer[64];
                const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
                return std::string(buffer, result.ptr);
            } else
                return std::to_string(value);
        }, constant);
    }

    struct Child
    {
        std::string label;
        const Node* node;
    };

    struct NodeDetails
    {
        std::string_view name = "Unknown";
        std::vector<Child> children;
        std::string properties;
    };

    template<class T>
    void describeValue(NodeDetails& details, std::string_view label, const T& value)
    {
        details.properties += ' ';
        details.properties += label;
        details.properties += '=';
        if constexpr (std::is_enum_v<T>)
            details.properties += render::enumName(value);
        else
            details.properties += constantText(ConstantValue{value});
    }

    NodeDetails describe(const Node& node)
    {
        NodeDetails details;
        const auto add = [&]<class T>(std::string_view label, const T& value)
        {
            if constexpr (requires { value.get(); })
            {
                if (value)
                    details.children.push_back({std::string(label), value.get()});
            }
            else
            {
                for (const auto& child : value)
                    if (child)
                        details.children.push_back({std::string(label), child.get()});
            }
        };

        if (const auto* named = dynamic_cast<const NamedDeclaration*>(&node); named && !named->name.empty())
            describeValue(details, "Name", named->name);
        if (const auto* reference = dynamic_cast<const Reference*>(&node); reference && !reference->name.empty())
            describeValue(details, "Name", reference->name);
        if (dynamic_cast<const EmptyDecl*>(&node))
            details.name = "EmptyDecl";
        else if (const auto* item = dynamic_cast<const FieldDecl*>(&node))
        {
            details.name = "FieldDecl";
            add("Modifiers", item->modifiers);
            add("Type", item->declaredType);
            add("Declarators", item->declarators);
        } else if (const auto* item = dynamic_cast<const AnnotationDecl*>(&node))
        {
            details.name = "AnnotationDecl";
            add("Modifiers", item->modifiers);
            add("Members", item->members);
        } else if (const auto* item = dynamic_cast<const AnnotationArg*>(&node))
        {
            details.name = "AnnotationArg";
            add("Value", item->value);
            if (item->argumentName && !item->reference)
                describeValue(details, "Name", *item->argumentName);
        } else if (const auto* item = dynamic_cast<const Annotation*>(&node))
        {
            details.name = "Annotation";
            add("Arguments", item->arguments);
        } else if (const auto* item = dynamic_cast<const ModifierFlag*>(&node))
        {
            details.name = "ModifierFlag";
            if (item->flagType)
                describeValue(details, "Keyword", *item->flagType);
            add("Annotation", item->annotation);
        } else if (const auto* item = dynamic_cast<const ArrayDimension*>(&node))
        {
            details.name = "ArrayDimension";
            add("Annotations", item->annotations);
        } else if (const auto* item = dynamic_cast<const TypeNode*>(&node))
        {
            details.name = "TypeNode";
            for (const auto& entry : item->typeAnnotations)
            {
                std::string label = "Type annotation";
                for (const auto& step : entry.path)
                {
                    switch (step.kind)
                    {
                        case TypePathKind::ArrayElement: label += " / array element"; break;
                        case TypePathKind::NestedType: label += " / nested type"; break;
                        case TypePathKind::WildcardBound: label += " / wildcard bound"; break;
                        case TypePathKind::TypeArgument: label += " / type argument " + std::to_string(step.argument); break;
                    }
                }
                details.children.push_back({smove(label), entry.annotation.get()});
            }
        } else if (const auto* item = dynamic_cast<const GenericParameter*>(&node))
        {
            details.name = "GenericParameter";
            add("Annotations", item->annotations);
            add("Bounds", item->bounds);
        } else if (const auto* item = dynamic_cast<const VariableDeclarator*>(&node))
        {
            details.name = "VariableDeclarator";
            add("Dimensions", item->dimensions);
            add("Initializer", item->initializer);
        } else if (const auto* item = dynamic_cast<const VariableDecl*>(&node))
        {
            details.name = "VariableDecl";
            add("Modifiers", item->modifiers);
            add("Type", item->declaredType);
            add("Declarators", item->declarators);
        } else if (const auto* item = dynamic_cast<const TypePattern*>(&node))
        {
            details.name = "TypePattern";
            add("Modifiers", item->modifiers);
            add("Type", item->declaredType);
        } else if (const auto* item = dynamic_cast<const RecordPattern*>(&node))
        {
            details.name = "RecordPattern";
            add("Type", item->declaredType);
            add("Components", item->components);
        } else if (dynamic_cast<const UnnamedPattern*>(&node))
            details.name = "UnnamedPattern";
        else if (const auto* item = dynamic_cast<const PackageDecl*>(&node))
        {
            details.name = "PackageDecl";
            add("Annotations", item->annotations);
        } else if (const auto* item = dynamic_cast<const ModuleDirective*>(&node))
        {
            details.name = "ModuleDirective";
            describeValue(details, "Kind", item->directiveType);
            for (const auto& name : item->targetNames)
                describeValue(details, "Target names", name);
            describeValue(details, "Static", item->isStatic);
            describeValue(details, "Transitive", item->isTransitive);
            describeValue(details, "Name", item->name);
        } else if (const auto* item = dynamic_cast<const ModuleDecl*>(&node))
        {
            details.name = "ModuleDecl";
            add("Annotations", item->annotations);
            describeValue(details, "Open", item->isOpen);
            add("Directives", item->directives);
        } else if (const auto* item = dynamic_cast<const CompilationUnit*>(&node))
        {
            details.name = "CompilationUnit";
            describeValue(details, "Kind", item->unitType);
            add("Package", item->packageDecl);
            add("Declarations", item->decls);
            add("Module", item->moduleDecl);
        } else if (const auto* item = dynamic_cast<const ParameterDecl*>(&node))
        {
            details.name = "ParameterDecl";
            add("Modifiers", item->modifiers);
            add("Type", item->declaredType);
            add("Dimensions", item->dimensions);
            add("Varargs", item->varargs);
            add("Default value", item->defaultValue);
        } else if (const auto* item = dynamic_cast<const ReceiverParameter*>(&node))
        {
            details.name = "ReceiverParameter";
            add("Type", item->declaredType);
        } else if (const auto* item = dynamic_cast<const MethodDecl*>(&node))
        {
            details.name = "MethodDecl";
            add("Modifiers", item->modifiers);
            add("Type parameters", item->typeParameters);
            add("Returns", item->writtenReturnType);
            add("Receiver", item->receiverParam);
            add("Parameters", item->parameters);
            add("Return dimensions", item->returnDimensions);
            add("Throws", item->thrownTypes);
            add("Default value", item->defaultValue);
            add("Body", item->body);
        } else if (const auto* item = dynamic_cast<const ConstructorDecl*>(&node))
        {
            details.name = "ConstructorDecl";
            add("Modifiers", item->modifiers);
            describeValue(details, "Compact", item->isCompact);
            add("Type parameters", item->typeParameters);
            add("Receiver", item->receiverParam);
            add("Parameters", item->parameters);
            add("Throws", item->thrownTypes);
            add("Body", item->body);
        } else if (const auto* item = dynamic_cast<const InitializerDecl*>(&node))
        {
            details.name = "InitializerDecl";
            describeValue(details, "Static", item->isStatic);
            add("Body", item->body);
        } else if (const auto* item = dynamic_cast<const ClassDecl*>(&node))
        {
            details.name = "ClassDecl";
            add("Modifiers", item->modifiers);
            add("Type parameters", item->typeParameters);
            add("Extends", item->superClass);
            add("Implements", item->interfaces);
            add("Permits", item->permittedTypes);
            add("Members", item->members);
        } else if (const auto* item = dynamic_cast<const InterfaceDecl*>(&node))
        {
            details.name = "InterfaceDecl";
            add("Modifiers", item->modifiers);
            add("Type parameters", item->typeParameters);
            add("Extends", item->superInterfaces);
            add("Permits", item->permittedTypes);
            add("Members", item->members);
        } else if (const auto* item = dynamic_cast<const EnumDecl*>(&node))
        {
            details.name = "EnumDecl";
            add("Modifiers", item->modifiers);
            add("Implements", item->interfaces);
            add("Members", item->members);
        } else if (const auto* item = dynamic_cast<const RecordComponent*>(&node))
        {
            details.name = "RecordComponent";
            add("Annotations", item->annotations);
            add("Type", item->declaredType);
            add("Varargs", item->varargs);
        } else if (const auto* item = dynamic_cast<const RecordDecl*>(&node))
        {
            details.name = "RecordDecl";
            add("Modifiers", item->modifiers);
            add("Type parameters", item->typeParameters);
            add("Components", item->components);
            add("Implements", item->interfaces);
            add("Members", item->members);
        } else if (const auto* item = dynamic_cast<const BlockStatement*>(&node))
        {
            details.name = "BlockStatement";
            add("Statements", item->statements);
        } else if (const auto* item = dynamic_cast<const DeclStatement*>(&node))
        {
            details.name = "DeclStatement";
            add("Declaration", item->declaration);
        } else if (const auto* item = dynamic_cast<const ExprStatement*>(&node))
        {
            details.name = "ExprStatement";
            add("Expression", item->expression);
        } else if (const auto* item = dynamic_cast<const ConstructorCallStatement*>(&node))
        {
            details.name = "ConstructorCallStatement";
            describeValue(details, "Super", item->isSuper);
            add("Qualifier", item->qualifier);
            add("Type arguments", item->typeArguments);
            add("Arguments", item->arguments);
        } else if (const auto* item = dynamic_cast<const ReturnStatement*>(&node))
        {
            details.name = "ReturnStatement";
            add("Value", item->value);
        } else if (const auto* item = dynamic_cast<const IfStatement*>(&node))
        {
            details.name = "IfStatement";
            add("Condition", item->condition);
            add("Then branch", item->thenBranch);
            add("Else branch", item->elseBranch);
        } else if (const auto* item = dynamic_cast<const WhileStatement*>(&node))
        {
            details.name = "WhileStatement";
            add("Condition", item->condition);
            add("Body", item->body);
        } else if (const auto* item = dynamic_cast<const DoWhileStatement*>(&node))
        {
            details.name = "DoWhileStatement";
            add("Body", item->body);
            add("Condition", item->condition);
        } else if (const auto* item = dynamic_cast<const ForStatement*>(&node))
        {
            details.name = "ForStatement";
            add("Initializer declaration", item->initializerDecl);
            add("Initializers", item->initializerExprs);
            add("Condition", item->condition);
            add("Updates", item->updateExprs);
            add("Body", item->body);
        } else if (const auto* item = dynamic_cast<const LabeledStatement*>(&node))
        {
            details.name = "LabeledStatement";
            describeValue(details, "Label", item->label);
            add("Statement", item->statement);
        } else if (const auto* item = dynamic_cast<const BreakStatement*>(&node))
        {
            details.name = "BreakStatement";
            if (item->label)
                describeValue(details, "Label", *item->label);
        } else if (const auto* item = dynamic_cast<const ContinueStatement*>(&node))
        {
            details.name = "ContinueStatement";
            if (item->label)
                describeValue(details, "Label", *item->label);
        } else if (const auto* item = dynamic_cast<const GotoStatement*>(&node))
        {
            details.name = "GotoStatement";
            describeValue(details, "Label", item->label);
        } else if (dynamic_cast<const EmptyStatement*>(&node))
            details.name = "EmptyStatement";
        else if (const auto* item = dynamic_cast<const SynchronizedStatement*>(&node))
        {
            details.name = "SynchronizedStatement";
            add("Monitor", item->monitorExpr);
            add("Body", item->body);
        } else if (const auto* item = dynamic_cast<const CatchClause*>(&node))
        {
            details.name = "CatchClause";
            add("Modifiers", item->modifiers);
            add("Exception types", item->exceptionTypes);
            add("Body", item->body);
        } else if (const auto* item = dynamic_cast<const TryStatement*>(&node))
        {
            details.name = "TryStatement";
            add("Try body", item->tryBlock);
            add("Catches", item->catches);
            add("Finally", item->finallyBlock);
        } else if (const auto* item = dynamic_cast<const ThrowStatement*>(&node))
        {
            details.name = "ThrowStatement";
            add("Value", item->value);
        } else if (const auto* item = dynamic_cast<const SwitchLabel*>(&node))
        {
            details.name = "SwitchLabel";
            add("Values", item->caseExprs);
            add("Patterns", item->patterns);
            describeValue(details, "Default", item->hasDefault);
            add("Guard", item->guardExpr);
        } else if (const auto* item = dynamic_cast<const SwitchCase*>(&node))
        {
            details.name = "SwitchCase";
            add("Labels", item->labels);
            add("Statements", item->statements);
            add("Rule expr", item->ruleExpr);
            add("Rule statement", item->ruleStatement);
        } else if (const auto* item = dynamic_cast<const SwitchStatement*>(&node))
        {
            details.name = "SwitchStatement";
            add("Selector", item->selectorExpr);
            add("Cases", item->cases);
        } else if (const auto* item = dynamic_cast<const YieldStatement*>(&node))
        {
            details.name = "YieldStatement";
            add("Value", item->value);
        } else if (const auto* item = dynamic_cast<const ArithmeticExpr*>(&node))
        {
            details.name = "ArithmeticExpr";
            describeValue(details, "Operator", item->op);
            add("Left", item->left);
            add("Right", item->right);
        } else if (const auto* item = dynamic_cast<const AssignExpr*>(&node))
        {
            details.name = "AssignExpr";
            describeValue(details, "Operator", item->op);
            add("Left", item->left);
            add("Right", item->right);
        } else if (const auto* item = dynamic_cast<const UpdateExpr*>(&node))
        {
            details.name = "UpdateExpr";
            add("Target", item->target);
            add("Value", item->value);
            describeValue(details, "Returns original value", item->returnOldValue);
        } else if (const auto* item = dynamic_cast<const CompareExpr*>(&node))
        {
            details.name = "CompareExpr";
            describeValue(details, "Operator", item->op);
            add("Left", item->left);
            add("Right", item->right);
        } else if (const auto* item = dynamic_cast<const LogicalExpr*>(&node))
        {
            details.name = "LogicalExpr";
            describeValue(details, "Operator", item->op);
            add("Left", item->left);
            add("Right", item->right);
        } else if (const auto* item = dynamic_cast<const BitwiseExpr*>(&node))
        {
            details.name = "BitwiseExpr";
            describeValue(details, "Operator", item->op);
            add("Left", item->left);
            add("Right", item->right);
        } else if (const auto* item = dynamic_cast<const ShiftExpr*>(&node))
        {
            details.name = "ShiftExpr";
            describeValue(details, "Operator", item->op);
            add("Left", item->left);
            add("Right", item->right);
        } else if (const auto* item = dynamic_cast<const UnaryExpr*>(&node))
        {
            details.name = "UnaryExpr";
            describeValue(details, "Operator", item->op);
            add("Operand", item->operand);
        } else if (const auto* item = dynamic_cast<const ConditionalExpr*>(&node))
        {
            details.name = "ConditionalExpr";
            add("Condition", item->condition);
            add("When true", item->whenTrue);
            add("When false", item->whenFalse);
        } else if (dynamic_cast<const NameExpr*>(&node))
            details.name = "NameExpr";
        else if (const auto* item = dynamic_cast<const ParenExpr*>(&node))
        {
            details.name = "ParenExpr";
            add("Expression", item->expression);
        } else if (const auto* item = dynamic_cast<const ThisExpr*>(&node))
        {
            details.name = "ThisExpr";
            if (!item->qualifier.empty())
                describeValue(details, "Qualifier", item->qualifier);
        } else if (const auto* item = dynamic_cast<const SuperExpr*>(&node))
        {
            details.name = "SuperExpr";
            if (!item->qualifier.empty())
                describeValue(details, "Qualifier", item->qualifier);
        } else if (const auto* item = dynamic_cast<const MemberAccessExpr*>(&node))
        {
            details.name = "MemberAccessExpr";
            add("Receiver", item->receiver);
        } else if (const auto* item = dynamic_cast<const ArrayAccessExpr*>(&node))
        {
            details.name = "ArrayAccessExpr";
            add("Array expr", item->arrayExpr);
            add("Index expr", item->indexExpr);
        } else if (const auto* item = dynamic_cast<const CallExpr*>(&node))
        {
            details.name = "CallExpr";
            add("Callee", item->callee);
            add("Type arguments", item->typeArguments);
            add("Arguments", item->arguments);
        } else if (const auto* item = dynamic_cast<const NewExpr*>(&node))
        {
            details.name = "NewExpr";
            add("Qualifier", item->qualifier);
            add("Type", item->classType);
            add("Type arguments", item->typeArguments);
            if (item->loweredReference)
            {
                add("Reference type", item->loweredReference->qualifier);
                add("Reference type arguments", item->loweredReference->arguments);
            }
            add("Arguments", item->arguments);
        } else if (const auto* item = dynamic_cast<const ArrayInitializerExpr*>(&node))
        {
            details.name = "ArrayInitializerExpr";
            add("Elements", item->elements);
        } else if (const auto* item = dynamic_cast<const ArrayDimensionExpr*>(&node))
        {
            details.name = "ArrayDimensionExpr";
            add("Annotations", item->annotations);
            add("Size", item->sizeExpr);
        } else if (const auto* item = dynamic_cast<const NewArrayExpr*>(&node))
        {
            details.name = "NewArrayExpr";
            add("Element type", item->elementType);
            add("Dimensions", item->dimensions);
            add("Initializer", item->initializer);
        } else if (const auto* item = dynamic_cast<const ClassLiteralExpr*>(&node))
        {
            details.name = "ClassLiteralExpr";
            add("Type", item->literalType);
        } else if (const auto* item = dynamic_cast<const CastExpr*>(&node))
        {
            details.name = "CastExpr";
            add("Cast type", item->castType);
            add("Additional bounds", item->additionalBounds);
            add("Value", item->value);
        } else if (const auto* item = dynamic_cast<const InstanceOfExpr*>(&node))
        {
            details.name = "InstanceOfExpr";
            add("Value", item->value);
            add("Test type", item->testType);
            add("Pattern", item->pattern);
        } else if (const auto* item = dynamic_cast<const SwitchExpr*>(&node))
        {
            details.name = "SwitchExpr";
            add("Selector", item->selectorExpr);
            add("Cases", item->cases);
        } else if (const auto* item = dynamic_cast<const IntExpr*>(&node))
        {
            details.name = "IntExpr";
            describeValue(details, "Value", item->value);
        } else if (const auto* item = dynamic_cast<const LongExpr*>(&node))
        {
            details.name = "LongExpr";
            describeValue(details, "Value", item->value);
        } else if (const auto* item = dynamic_cast<const FloatExpr*>(&node))
        {
            details.name = "FloatExpr";
            describeValue(details, "Value", item->value);
        } else if (const auto* item = dynamic_cast<const DoubleExpr*>(&node))
        {
            details.name = "DoubleExpr";
            describeValue(details, "Value", item->value);
        } else if (const auto* item = dynamic_cast<const CharExpr*>(&node))
        {
            details.name = "CharExpr";
            describeValue(details, "Value", item->value);
        } else if (const auto* item = dynamic_cast<const ShortExpr*>(&node))
        {
            details.name = "ShortExpr";
            describeValue(details, "Value", item->value);
        } else if (const auto* item = dynamic_cast<const ByteExpr*>(&node))
        {
            details.name = "ByteExpr";
            describeValue(details, "Value", item->value);
        } else if (const auto* item = dynamic_cast<const BooleanExpr*>(&node))
        {
            details.name = "BooleanExpr";
            describeValue(details, "Value", item->value);
        } else if (const auto* item = dynamic_cast<const StringExpr*>(&node))
        {
            details.name = "StringExpr";
            describeValue(details, "Value", item->value);
        } else if (dynamic_cast<const NullExpr*>(&node))
            details.name = "NullExpr";
        else if (const auto* item = dynamic_cast<const ConversionExpr*>(&node))
        {
            details.name = "ConversionExpr";
            describeValue(details, "Conversion", item->conversion);
            add("Value", item->value);
        } else if (dynamic_cast<const InstanceInitStatement*>(&node))
            details.name = "InstanceInitStatement";
        else if (dynamic_cast<const UpdateValueExpr*>(&node))
            details.name = "UpdateValueExpr";
        else if (dynamic_cast<const TypeReference*>(&node))
            details.name = "TypeReference";
        else if (const auto* item = dynamic_cast<const ArrayLength*>(&node))
        {
            details.name = "ArrayLength";
            add("Receiver", item->receiver);
        }
        return details;
    }

    class Renderer
    {
    public:
        explicit Renderer(const SymbolicAST& ast) : ast(ast) {}
        std::string renderUnit(const Path& file, const CompilationUnit& unit) const;

    private:
        const SymbolicAST& ast;
        std::string typeText(TypeId id) const;
        std::string typeList(const std::vector<TypeId>& types, std::string_view separator = ", ") const;
        std::string symbolText(SymbolId id) const;
        std::string nodeText(const Node& node, const NodeDetails& details) const;
        void children(const NodeDetails& details, const std::string& indent, std::string& output) const;
    };

    std::string Renderer::typeList(const std::vector<TypeId>& types, std::string_view separator) const
    {
        std::string text;
        for (auto type : types)
        {
            if (!text.empty())
                text += separator;
            text += typeText(type);
        }
        return text;
    }

    std::string Renderer::typeText(TypeId id) const
    {
        if (id == TypeId::Invalid)
            return "<unbound>";
        return std::visit([&]<class T>(const T& type) -> std::string
        {
            if constexpr (std::is_same_v<T, PrimitiveType>)
                return std::string(render::enumName(type));
            else if constexpr (std::is_same_v<T, semantic::SpecialType>)
            {
                if (type == semantic::SpecialType::Void) return "void";
                if (type == semantic::SpecialType::Null) return "null";
                return "<error>";
            } else if constexpr (std::is_same_v<T, semantic::DeclaredType>)
            {
                const auto& symbol = ast.symbols.at(type.declaration);
                auto text = type.enclosingType == TypeId::Invalid ? render::quoteUtf16(symbol.qualifiedName, '\'')
                    : typeText(type.enclosingType) + '.' + render::quoteUtf16(symbol.name, '\'');
                if (!type.arguments.empty())
                    text += '<' + typeList(type.arguments) + '>';
                return text;
            } else if constexpr (std::is_same_v<T, semantic::ArrayType>)
                return typeText(type.component) + "[]";
            else if constexpr (std::is_same_v<T, semantic::TypeVariable>)
                return render::quoteUtf16(ast.symbols.at(type.declaration).qualifiedName, '\'');
            else if constexpr (std::is_same_v<T, semantic::CapturedType>)
                return "capture of " + typeText(type.wildcard);
            else if constexpr (std::is_same_v<T, semantic::WildcardType>)
            {
                if (type.kind == semantic::WildcardKind::Extends) return "? extends " + typeText(type.bound);
                if (type.kind == semantic::WildcardKind::Super) return "? super " + typeText(type.bound);
                return "?";
            } else
                return typeList(type.bounds, " & ");
        }, ast.types.at(id));
    }

    std::string Renderer::symbolText(SymbolId id) const
    {
        const auto& symbol = ast.symbols.at(id);
        std::string text = "#" + std::to_string(static_cast<std::uint32_t>(id)) + ' '
            + render::quoteUtf16(symbol.qualifiedName, '\'');
        if (const auto* method = std::get_if<semantic::ExecutableSymbol>(&symbol.data))
        {
            std::vector<TypeId> parameters;
            if (method->externalEnclosingParameter != TypeId::Invalid)
                parameters.push_back(method->externalEnclosingParameter);
            for (auto parameter : method->parameters)
                parameters.push_back(std::get<semantic::VariableSymbol>(ast.symbols.at(parameter).data).type);
            text += '(' + typeList(parameters) + ')';
            if (method->returnType != TypeId::Invalid)
                text += " -> " + typeText(method->returnType);
            if (method->isBridge)
                text += " [bridge, synthetic]";
        }
        return text;
    }

    std::string Renderer::nodeText(const Node& node, const NodeDetails& details) const
    {
        std::string text(details.name);
        text += " @" + std::to_string(static_cast<std::uint32_t>(node.id));
        const auto* named = dynamic_cast<const NamedDeclaration*>(&node);
        const auto* declaration = named ? named->symbol : nullptr;
        if (declaration)
        {
            text += " declares " + symbolText(declaration->id);
            if (const auto* type = std::get_if<semantic::TypeSymbol>(&declaration->data))
            {
                if (type->binaryName != type->canonicalName)
                    text += " binary=" + render::quoteUtf16(type->binaryName);
                if (type->superclass != TypeId::Invalid)
                    text += " superclass=" + typeText(type->superclass);
                if (!type->interfaces.empty())
                    text += " interfaces=(" + typeList(type->interfaces) + ')';
            }
        }
        if (const auto* type = dynamic_cast<const TypeDecl*>(&node); type && type->implicitSuperConstructor)
            text += " refers " + symbolText(type->implicitSuperConstructor->id);
        if (const auto* bound = dynamic_cast<const Reference*>(&node); bound && bound->reference)
            text += " refers " + symbolText(bound->reference->id);
        const auto* invocable = dynamic_cast<const Invocable*>(&node);
        if (invocable && invocable->reference)
            text += " refers " + symbolText(invocable->reference->id);

        const auto* expression = dynamic_cast<const Expr*>(&node);
        TypeId type = TypeId::Invalid;
        const ConstantValue* constant = nullptr;
        if (expression)
        {
            type = expression->type;
            if (expression->constantValue)
                constant = &*expression->constantValue;
        }
        else if (const auto* written = dynamic_cast<const TypeNode*>(&node))
            type = written->type;
        else if (declaration)
        {
            if (const auto* variable = std::get_if<semantic::VariableSymbol>(&declaration->data))
            {
                type = variable->type;
                if (variable->constantValue)
                    constant = &*variable->constantValue;
            }
            else if (const auto* method = std::get_if<semantic::ExecutableSymbol>(&declaration->data))
                type = method->returnType;
        }
        if (type != TypeId::Invalid)
            text += " type=" + typeText(type);
        if (expression && expression->targetType != TypeId::Invalid && expression->targetType != type)
            text += " targetType=" + typeText(expression->targetType);
        if (constant)
            text += " constant=" + constantText(*constant);

        if (invocable && invocable->invocation)
        {
            const auto& call = *invocable->invocation;
            text += " dispatch=" + std::string(dispatchName(call.dispatch));
            if (call.target)
                text += " invokes " + symbolText(call.target->id);
            else
                text += " constructs " + typeText(call.arrayType);
            if (call.receiverType != TypeId::Invalid)
                text += " receiver=" + typeText(call.receiverType);
            text += " signature=(" + typeList(call.signature.parameterTypes) + ')';
            if (call.signature.returnType != TypeId::Invalid)
                text += " -> " + typeText(call.signature.returnType);
            if (!call.signature.thrownTypes.empty())
                text += " throws " + typeList(call.signature.thrownTypes);
        }
        if (const auto* access = dynamic_cast<const ValueReferenceExpr*>(&node))
        {
            if (access->readAccessor)
                text += " read=" + symbolText(access->readAccessor->id);
            if (access->writeAccessor)
                text += " write=" + symbolText(access->writeAccessor->id);
        }

        NodeId target = NodeId::Invalid;
        if (const auto* jump = dynamic_cast<const JumpStatement*>(&node))
            target = jump->destination;
        else if (const auto* yield = dynamic_cast<const YieldStatement*>(&node))
            target = yield->switchTarget;
        else if (const auto* oldValue = dynamic_cast<const UpdateValueExpr*>(&node))
            target = oldValue->updateTarget;
        else if (const auto* init = dynamic_cast<const InstanceInitStatement*>(&node); init && init->initializer)
            target = init->initializer->id;
        if (target != NodeId::Invalid)
            text += " target=@" + std::to_string(static_cast<std::uint32_t>(target));
        return text + details.properties;
    }

    void Renderer::children(const NodeDetails& details, const std::string& indent, std::string& output) const
    {
        for (std::size_t i = 0; i < details.children.size(); ++i)
        {
            const auto& child = details.children[i];
            const auto childDetails = describe(*child.node);
            const bool last = i + 1 == details.children.size();
            output += indent + (last ? "└── " : "├── ") + std::string(child.label) + "  "
                + nodeText(*child.node, childDetails) + '\n';
            children(childDetails, indent + (last ? "    " : "│   "), output);
        }
    }

    std::string Renderer::renderUnit(const Path& file, const CompilationUnit& unit) const
    {
        const auto details = describe(unit);
        std::string output = file.string() + '\n' + nodeText(unit, details);
        if (unit.package)
            output += " package=" + symbolText(unit.package->id);
        if (unit.module)
            output += " module=" + symbolText(unit.module->id);
        output += '\n';
        children(details, {}, output);
        return output;
    }
}

std::string SymbolicASTRenderTool::render(const Path& file, const javac::symbolic::CompilationUnit& unit,
    const javac::symbolic::SymbolicAST& ast)
{
    return Renderer(ast).renderUnit(file, unit);
}
