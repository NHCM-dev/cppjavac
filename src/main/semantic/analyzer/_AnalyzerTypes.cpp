//
// Created by NHCM on 2026/12/7.
//

#include "SemanticAnalyzer.h"

namespace javac::semantic
{
    SymbolId SemanticAnalyzer::resolveTypeSymbol(ustr_view canonicalName, SourceUnitId unitId)
    {
        //TODO: implementation of this
    }

    TypeId SemanticAnalyzer::resolveType(const ast::TypeNode& typeNode, SourceUnitId unitId, ScopeId scopeId)
    {
        //TODO: implementation of this

        switch (typeNode.objectType)
        {
            case ast::ObjectType::Void:
                return typeVoid();
            case ast::ObjectType::Primitive:
                return typePrimitive(typeNode.primitiveType.value());
            case ast::ObjectType::Class:
            {
                DeclaredType declaredType;

                std::vector<ustr> namepartsstr;
                namepartsstr.reserve(typeNode.nameParts.size());
                for (const auto& namePart : typeNode.nameParts)
                {
                    namepartsstr.push_back(namePart.name);
                }

                ustr partialName = jcutils::join(namepartsstr, '.');
                SourceUnit& sourceUnit = querySourceUnit(unitId);
            }
            case ast::ObjectType::GenericClass:
            {

            }
            case ast::ObjectType::Inferred:
            {

            }
        }

        return TypeId::Invalid;
    }

    SymbolId SemanticAnalyzer::registerTopLevelType(const ast::TypeDecl* typeDecl, SourceUnitId unitId, SymbolId owner, ScopeId parentScope)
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

        for (const auto& member : typeDecl->members)
        {
            if (const auto* nested = dynamic_cast<const ast::TypeDecl*>(member.get()))
            {
                registerMemberType(nested, unitId, typeSymbolId);
            }
        }

        return typeSymbolId;
    }

    SymbolId SemanticAnalyzer::registerMemberType(const ast::TypeDecl* typeDecl, SourceUnitId unitId, SymbolId owner)
    {
        TypeSymbol type;

        TypeSymbol& ownerType = queryAsTypeSymbol(owner);
        type.canonicalName = ownerType.canonicalName + u'.' + typeDecl->name;
        type.binaryName = ownerType.binaryName + u'$' + typeDecl->name;

        ScopeNames& names = queryScope(ownerType.memberScope).types;
        const SymbolId typeSymbolId = addTypeDeclaration(names, *typeDecl, unitId, owner, ownerType.memberScope, smove(type));

        for (const auto& member : typeDecl->members)
        {
            if (const auto* nested = dynamic_cast<const ast::TypeDecl*>(member.get()))
            {
                registerMemberType(nested, unitId, typeSymbolId);
            }
        }

        return typeSymbolId;
    }
}
