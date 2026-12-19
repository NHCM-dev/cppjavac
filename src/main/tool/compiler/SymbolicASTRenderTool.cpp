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

    std::string_view kindName(NodeKind kind)
    {
        switch (kind)
        {
#define SYMBOLIC_NODE(name) case NodeKind::name: return #name;
#include "main/semantic/binder/SymbolicNodes.inc"
#undef SYMBOLIC_NODE
        }
        return "Unknown";
    }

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
        std::string nodeText(const Node& node) const;
        void children(const Node& node, std::string indent, std::string& output) const;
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

    std::string Renderer::nodeText(const Node& node) const
    {
        std::string text;
        if (!node.role.empty())
            text = std::string(node.role) + "  ";
        text += kindName(node.kind);
        text += " @" + std::to_string(static_cast<std::uint32_t>(node.id));
        if (node.declaration != SymbolId::Invalid)
        {
            text += " declares " + symbolText(node.declaration);
            const auto& symbol = ast.symbols.at(node.declaration);
            if (const auto* type = std::get_if<semantic::TypeSymbol>(&symbol.data))
            {
                if (type->binaryName != type->canonicalName)
                    text += " binary=" + render::quoteUtf16(type->binaryName);
                if (type->superclass != TypeId::Invalid)
                    text += " superclass=" + typeText(type->superclass);
                if (!type->interfaces.empty())
                    text += " interfaces=(" + typeList(type->interfaces) + ')';
            }
        }
        if (node.reference != SymbolId::Invalid)
            text += " refers " + symbolText(node.reference);
        if (node.type != TypeId::Invalid)
            text += " type=" + typeText(node.type);
        if (node.targetType != TypeId::Invalid && node.targetType != node.type)
            text += " targetType=" + typeText(node.targetType);
        if (node.constantValue)
            text += " constant=" + constantText(*node.constantValue);
        if (node.invocation)
        {
            const auto& call = *node.invocation;
            if (node.dispatch)
                text += " dispatch=" + std::string(dispatchName(*node.dispatch));
            if (const auto* target = std::get_if<SymbolId>(&call.target))
                text += " invokes " + symbolText(*target);
            else
                text += " constructs " + typeText(std::get<semantic::ArrayConstructorTarget>(call.target).arrayType);
            if (call.receiverType != TypeId::Invalid)
                text += " receiver=" + typeText(call.receiverType);
            text += " signature=(" + typeList(call.signature.parameterTypes) + ')';
            if (call.signature.returnType != TypeId::Invalid)
                text += " -> " + typeText(call.signature.returnType);
            if (!call.signature.thrownTypes.empty())
                text += " throws " + typeList(call.signature.thrownTypes);
        }
        if (node.fieldAccessors)
        {
            if (node.fieldAccessors->read != SymbolId::Invalid)
                text += " read=" + symbolText(node.fieldAccessors->read);
            if (node.fieldAccessors->write != SymbolId::Invalid)
                text += " write=" + symbolText(node.fieldAccessors->write);
        }
        if (node.flowTarget != NodeId::Invalid)
            text += " target=@" + std::to_string(static_cast<std::uint32_t>(node.flowTarget));
        for (const auto& property : node.properties)
        {
            text += " ";
            text += property.role;
            text += '=';
            text += std::visit([]<class T>(const T& value) -> std::string
            {
                if constexpr (std::is_same_v<T, ConstantValue>)
                    return constantText(value);
                else
                    return std::string(render::enumName(value));
            }, property.value);
        }
        return text;
    }

    void Renderer::children(const Node& node, std::string indent, std::string& output) const
    {
        for (std::size_t i = 0; i < node.children.size(); ++i)
        {
            const auto& child = node.children[i];
            const bool last = i + 1 == node.children.size();
            output += indent + (last ? "└── " : "├── ") + nodeText(child) + '\n';
            children(child, indent + (last ? "    " : "│   "), output);
        }
    }

    std::string Renderer::renderUnit(const Path& file, const CompilationUnit& unit) const
    {
        std::string output = file.string() + '\n' + nodeText(unit.tree);
        if (unit.package != SymbolId::Invalid)
            output += " package=" + symbolText(unit.package);
        if (unit.module != SymbolId::Invalid)
            output += " module=" + symbolText(unit.module);
        output += '\n';
        children(unit.tree, {}, output);
        return output;
    }
}

std::string SymbolicASTRenderTool::render(const Path& file, const javac::symbolic::CompilationUnit& unit,
    const javac::symbolic::SymbolicAST& ast)
{
    return Renderer(ast).renderUnit(file, unit);
}
