#include "ASTTransformer.h"
#include "TypedLoweringWalker.h"

namespace javac
{
    class VarargsLowering : public TypedLoweringWalker
    {
    public:
        explicit VarargsLowering(semantic::SemanticResult& semantics) : TypedLoweringWalker(semantics) {}

    protected:
        void arguments(const ast::ASTNode& call, std::vector<uptr<ast::Expr>>& args) override;
        void parameters(const std::vector<uptr<ast::ParameterDecl>>& parameters) override;
        void declaration(ast::Decl& node) override;
        void packVarargs(const ast::ASTNode& call, std::vector<uptr<ast::Expr>>& args);
        void arrayRecordComponents(ast::RecordDecl& record);
        void appendArrayDimension(ast::TypeNode& type, ast::ArrayDimension dimension);
    };

    void VarargsLowering::arguments(const ast::ASTNode& call, std::vector<uptr<ast::Expr>>& args)
    {
        LoweringWalker::arguments(call, args);
        packVarargs(call, args);
    }

    void VarargsLowering::declaration(ast::Decl& node)
    {
        if (auto* record = dynamic_cast<ast::RecordDecl*>(&node))
            arrayRecordComponents(*record);
        LoweringWalker::declaration(node);
    }

    void VarargsLowering::packVarargs(const ast::ASTNode& call, std::vector<uptr<ast::Expr>>& args)
    {
        const auto entry = semantics.invocations.find(&call);
        if (entry == semantics.invocations.end() || !entry->second.usesVariableArity)
            return;

        auto& binding = entry->second;
        const auto& parameters = binding.signature.parameterTypes;
        if (parameters.empty() || args.size() < parameters.size() - 1)
            throw std::logic_error("Invalid variable-arity invocation");

        const TypeId arrayType = parameters.back();
        auto array = makeUniq<ast::NewArrayExpr>();
        array->dimensions.emplace_back();
        TypeId element = arrayType;
        while (const auto* nested = std::get_if<semantic::ArrayType>(&semantics.requireType(element)))
        {
            element = erasureBound(nested->component);
            if (element == TypeId::Invalid)
            {
                element = internType(semantic::DeclaredType{
                    .declaration = semantics.classes.at(ustr(JAVA_LANG_OBJECT))
                });
            }
            if (std::holds_alternative<semantic::ArrayType>(semantics.requireType(element)))
                array->dimensions.emplace_back();
        }
        if (const auto* primitive = std::get_if<PrimitiveType>(&semantics.requireType(element)))
        {
            array->elementType.objectType = ast::ObjectType::Primitive;
            array->elementType.primitiveType = *primitive;
        } else
        {
            const auto& declared = std::get<semantic::DeclaredType>(semantics.requireType(element));
            ustr_view name = semantics.requireTypeSymbol(declared.declaration).canonicalName;
            for (;;)
            {
                const auto separator = name.find(u'.');
                array->elementType.nameParts.emplace_back().name = name.substr(0, separator);
                if (separator == ustr_view::npos)
                    break;
                name.remove_prefix(separator + 1);
            }
            semantics.references.emplace(&array->elementType, declared.declaration);
        }
        semantics.writtenTypes.emplace(&array->elementType, element);

        const std::size_t fixedCount = parameters.size() - 1;
        array->initializer = makeUniq<ast::ArrayInitializerExpr>();
        auto& elements = array->initializer->elements;
        elements.reserve(args.size() - fixedCount);
        for (std::size_t i = fixedCount; i < args.size(); ++i)
            elements.push_back(smove(args[i]));
        args.resize(fixedCount);
        const semantic::ExpressionInfo arrayInfo{.type = arrayType, .targetType = arrayType};
        semantics.expressions.emplace(array->initializer.get(), arrayInfo);
        semantics.expressions.emplace(array.get(), arrayInfo);
        args.push_back(smove(array));
        binding.usesVariableArity = false;
    }

    void VarargsLowering::parameters(const std::vector<uptr<ast::ParameterDecl>>& parameters)
    {
        for (const auto& parameter : parameters)
        {
            if (parameter->varargs)
            {
                appendArrayDimension(*parameter->type, smove(*parameter->varargs));
                parameter->varargs.reset();
            }
        }
        LoweringWalker::parameters(parameters);
    }

    void VarargsLowering::arrayRecordComponents(ast::RecordDecl& record)
    {
        for (auto& component : record.components)
        {
            if (!component.varargs)
                continue;
            appendArrayDimension(component.type, smove(*component.varargs));
            component.varargs.reset();
        }
    }

    void VarargsLowering::appendArrayDimension(ast::TypeNode& type, ast::ArrayDimension dimension)
    {
        const TypeId original = semantics.requireWrittenTypeId(type);
        if (type.objectType != ast::ObjectType::Array)
        {
            const auto reference = semantics.findReferenceId(type);
            const auto range = type.range;
            auto element = makeUniq<ast::TypeNode>(smove(type));
            semantics.writtenTypes.emplace(element.get(), original);
            if (reference)
            {
                semantics.references.erase(&type);
                semantics.references.emplace(element.get(), *reference);
            }
            type = ast::TypeNode{};
            type.objectType = ast::ObjectType::Array;
            type.range = range;
            type.elementType = smove(element);
        }
        type.dimensions.push_back(smove(dimension));
        semantics.writtenTypes.insert_or_assign(&type, internType(semantic::ArrayType{.component = original}));
    }

    void ASTTransformer::alterVarargs()
    {
        VarargsLowering lowering(semantics);
        for (auto& entry : parserResults)
            lowering.walk(entry.second.compilationUnit);
    }
}
