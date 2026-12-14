#include "SemanticAnalyzer.h"

namespace javac::semantic
{
    std::unordered_map<ustr, SymbolId> SemanticAnalyzer::signatureVariables(SymbolId owner)
    {
        const TypeSymbol* type = std::get_if<TypeSymbol>(&querySymbol(owner).data);
        if (!type)
        {
            return {};
        }

        const SymbolId enclosing = querySymbol(owner).owner;
        std::unordered_map<ustr, SymbolId> variables;
        if (enclosing != SymbolId::Invalid)
        {
            variables = signatureVariables(enclosing);
        }
        for (SymbolId parameter : type->typeParameters)
        {
            variables.insert_or_assign(querySymbol(parameter).name, parameter);
        }
        return variables;
    }

    std::vector<SymbolId> SemanticAnalyzer::registerSignatureParameters(
        const std::vector<bc::SignatureParameter>& parameters, SymbolId owner,
        std::unordered_map<ustr, SymbolId>& variables)
    {
        std::vector<SymbolId> ids;
        for (const bc::SignatureParameter& parameter : parameters)
        {
            const SymbolId id = addSymbol(SymbolRecord{
                .name = parameter.name,
                .owner = owner,
                .origin = querySymbol(owner).origin,
                .data = TypeParameterSymbol{}
            });
            variables.insert_or_assign(parameter.name, id);
            ids.push_back(id);
        }
        return ids;
    }

    TypeId SemanticAnalyzer::resolveSignatureType(const bc::SignatureType& type,
                                                  const std::unordered_map<ustr, SymbolId>& variables,
                                                  const Path& preferred)
    {
        switch (type.tag)
        {
            case u'T':
            {
                const auto variable = variables.find(type.name);
                if (variable == variables.end())
                {
                    return TypeId::Invalid;
                }
                return addType(TypeVariable{.declaration = variable->second});
            }
            case u'L':
            {
                const SymbolId symbol = loadExternalType(type.name, SourceUnitId::Invalid, preferred);
                if (symbol == SymbolId::Invalid)
                {
                    return TypeId::Invalid;
                }
                DeclaredType declared{.declaration = symbol};
                if (type.enclosing)
                {
                    declared.enclosingType = resolveSignatureType(*type.enclosing, variables, preferred);
                }
                for (const bc::SignatureType& argument : type.arguments)
                {
                    const TypeId id = resolveSignatureType(argument, variables, preferred);
                    if (id == TypeId::Invalid)
                    {
                        return TypeId::Invalid;
                    }
                    declared.arguments.push_back(id);
                }
                declared.isRaw = declared.arguments.empty() && !queryAsTypeSymbol(symbol).typeParameters.empty();
                return addType(smove(declared));
            }
            case u'[':
            {
                const TypeId component = resolveSignatureType(type.arguments.front(), variables, preferred);
                return component == TypeId::Invalid ? TypeId::Invalid : addType(ArrayType{.component = component});
            }
            case u'+':
            case u'-':
            {
                const TypeId bound = resolveSignatureType(type.arguments.front(), variables, preferred);
                if (bound == TypeId::Invalid)
                {
                    return TypeId::Invalid;
                }
                const WildcardKind kind = type.tag == u'+' ? WildcardKind::Extends : WildcardKind::Super;
                return addType(WildcardType{.kind = kind, .bound = bound});
            }
            case u'*':
                return addType(WildcardType{});
            case u'V':
                return typeVoid();
            default:
            {
                const opt<bc::FieldDescriptor> primitive = bc::parseFieldDescriptor(ustr_view(&type.tag, 1));
                return primitive ? resolveDescriptorType(*primitive) : TypeId::Invalid;
            }
        }
    }

    void SemanticAnalyzer::readClassSignature(SymbolId owner, const bc::ClassFile& file)
    {
        const opt<ustr_view> text = file.getSignature(file.getClassAttributes());
        if (!text)
        {
            return;
        }
        const opt<bc::GenericSignature> signature = bc::parseClassSignature(*text);
        if (!signature)
        {
            return;
        }

        std::unordered_map<ustr, SymbolId> variables = signatureVariables(owner);
        const Path& preferred = std::get<ClassFileDeclaration>(querySymbol(owner).origin).container;
        TypeSymbol& type = queryAsTypeSymbol(owner);
        type.typeParameters = registerSignatureParameters(signature->parameters, owner, variables);
        for (std::size_t i = 0; i < signature->parameters.size(); ++i)
        {
            for (const bc::SignatureType& bound : signature->parameters[i].bounds)
            {
                const TypeId resolved = resolveSignatureType(bound, variables, preferred);
                if (resolved != TypeId::Invalid)
                {
                    queryAsTypeParameterSymbol(type.typeParameters[i]).upperBounds.push_back(resolved);
                }
            }
        }
        std::vector<TypeId> supertypes;
        for (const bc::SignatureType& parent : signature->types)
        {
            const TypeId resolved = resolveSignatureType(parent, variables, preferred);
            if (resolved == TypeId::Invalid)
            {
                return;
            }
            supertypes.push_back(resolved);
        }
        if (!file.isInterface())
        {
            type.superclass = supertypes.front();
        }
        type.interfaces.assign(supertypes.begin() + 1, supertypes.end());
    }
} // namespace javac::semantic
