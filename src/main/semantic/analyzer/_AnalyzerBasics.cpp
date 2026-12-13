//
// Created by NHCM on 2026/11/29.
//

#include "SemanticAnalyzer.h"

#include <span>
#include <stdexcept>
#include <utility>

namespace javac::semantic
{
    TypeId SemanticAnalyzer::typeVoid()
    {
        if (voidTypeId != TypeId::Invalid)
            return voidTypeId;
        voidTypeId = addType(SpecialType::Void);
        return voidTypeId;
    }

    TypeId SemanticAnalyzer::typeBoolean()
    {
        if (booleanTypeId != TypeId::Invalid)
            return booleanTypeId;
        booleanTypeId = addType(PrimitiveType::Boolean);
        return booleanTypeId;
    }

    TypeId SemanticAnalyzer::typeChar()
    {
        if (charTypeId != TypeId::Invalid)
            return charTypeId;
        charTypeId = addType(PrimitiveType::Char);
        return charTypeId;
    }

    TypeId SemanticAnalyzer::typeByte()
    {
        if (byteTypeId != TypeId::Invalid)
            return byteTypeId;
        byteTypeId = addType(PrimitiveType::Byte);
        return byteTypeId;
    }

    TypeId SemanticAnalyzer::typeShort()
    {
        if (shortTypeId != TypeId::Invalid)
            return shortTypeId;
        shortTypeId = addType(PrimitiveType::Short);
        return shortTypeId;
    }

    TypeId SemanticAnalyzer::typeInt()
    {
        if (intTypeId != TypeId::Invalid)
            return intTypeId;
        intTypeId = addType(PrimitiveType::Int);
        return intTypeId;
    }

    TypeId SemanticAnalyzer::typeLong()
    {
        if (longTypeId != TypeId::Invalid)
            return longTypeId;
        longTypeId = addType(PrimitiveType::Long);
        return longTypeId;
    }

    TypeId SemanticAnalyzer::typeFloat()
    {
        if (floatTypeId != TypeId::Invalid)
            return floatTypeId;
        floatTypeId = addType(PrimitiveType::Float);
        return floatTypeId;
    }

    TypeId SemanticAnalyzer::typeDouble()
    {
        if (doubleTypeId != TypeId::Invalid)
            return doubleTypeId;
        doubleTypeId = addType(PrimitiveType::Double);
        return doubleTypeId;
    }

    SourceUnitId SemanticAnalyzer::nextSourceUnitId()
    {
        return SourceUnitId{++sourceUnitIdCounter};
    }

    TypeId SemanticAnalyzer::nextTypeId()
    {
        return TypeId{++typeIdCounter};
    }

    ScopeId SemanticAnalyzer::nextScopeId()
    {
        return ScopeId{++scopeIdCounter};
    }

    SymbolId SemanticAnalyzer::nextSymbolId()
    {
        return SymbolId{++symbolIdCounter};
    }

    void SemanticAnalyzer::noticeError(
        SemanticErrorKind kind, SourceUnitId sourceUnitId,
        opt<SourceRange> range,
        const std::vector<SymbolId>& involvedSymbols,
        const std::vector<TypeId>& involvedTypes,
        opt<ustr> missingClassName, ustr_view name)
    {
        result.errors.emplace_back(kind, sourceUnitId, range, involvedSymbols, involvedTypes, smove(missingClassName),
                                   ustr(name));
    }

    SourceUnitId SemanticAnalyzer::addSourceUnit(SourceUnit unit)
    {
        const auto id = nextSourceUnitId();
        sourceUnits().emplace(id, smove(unit));
        return id;
    }

    SymbolId SemanticAnalyzer::addSymbol(SymbolRecord symbol)
    {
        const auto id = nextSymbolId();
        symbols().emplace(id, smove(symbol));
        return id;
    }

    ScopeId SemanticAnalyzer::addScope(ScopeRecord scope)
    {
        const auto id = nextScopeId();
        scopes().emplace(id, smove(scope));
        return id;
    }

    TypeId SemanticAnalyzer::addType(TypeRecord type)
    {
        const auto id = nextTypeId();
        types().emplace(id, smove(type));
        return id;
    }

    SymbolId SemanticAnalyzer::findPackage(const ustr& name) const
    {
        const auto entry = result.packages.find(name);
        return entry == result.packages.end() ? SymbolId::Invalid : entry->second;
    }

    ScopeRecord& SemanticAnalyzer::packageScope(SymbolId packageId)
    {
        const auto& package = std::get<PackageSymbol>(querySymbol(packageId).data);
        return queryScope(package.memberScope);
    }

    SymbolId SemanticAnalyzer::getOrAddPackage(const ustr& name, SymbolOrigin origin)
    {
        const SymbolId existing = findPackage(name);
        if (existing != SymbolId::Invalid)
        {
            return existing;
        }

        const ScopeId scopeId = addScope(ScopeRecord{.kind = ScopeKind::Package});
        const SymbolId packageId = addSymbol(SymbolRecord{
            .name = name,
            .origin = smove(origin),
            .data = PackageSymbol{.qualifiedName = name, .memberScope = scopeId}
        });
        queryScope(scopeId).owner = packageId;
        packages().emplace(name, packageId);
        return packageId;
    }

    SymbolId SemanticAnalyzer::addDeclaration(ScopeNames& names, const ast::ASTNode& declaration, SymbolRecord symbol)
    {
        auto& entries = names[symbol.name];
        const auto id = addSymbol(smove(symbol));
        entries.push_back({id});
        declarations().emplace(&declaration, id);
        return id;
    }

    void SemanticAnalyzer::checkDuplicateDeclaration(const std::vector<ScopeEntry>& entries,
                                                     SourceUnitId unitId, opt<SourceRange> range)
    {
        if (entries.size() <= 1)
        {
            return;
        }

        std::vector<SymbolId> conflicts;
        conflicts.reserve(entries.size());
        for (const auto& entry : entries)
        {
            conflicts.push_back(entry.symbol);
        }
        noticeError(SemanticErrorKind::DuplicateDeclaration, unitId, range, conflicts);
    }

    SymbolTable& SemanticAnalyzer::symbols()
    {
        return result.symbols;
    }

    ScopeTable& SemanticAnalyzer::scopes()
    {
        return result.scopes;
    }

    TypeTable& SemanticAnalyzer::types()
    {
        return result.types;
    }

    SourceUnit& SemanticAnalyzer::querySourceUnit(SourceUnitId id)
    {
        return sourceUnits().at(id);
    }

    SymbolRecord& SemanticAnalyzer::querySymbol(SymbolId id)
    {
        return symbols().at(id);
    }

    ScopeRecord& SemanticAnalyzer::queryScope(ScopeId id)
    {
        return scopes().at(id);
    }

    TypeRecord& SemanticAnalyzer::queryType(TypeId id)
    {
        return types().at(id);
    }

    PackageSymbol& SemanticAnalyzer::queryAsPackageSymbol(SymbolId id)
    {
        return std::get<PackageSymbol>(querySymbol(id).data);
    }

    TypeSymbol& SemanticAnalyzer::queryAsTypeSymbol(SymbolId id)
    {
        return std::get<TypeSymbol>(querySymbol(id).data);
    }

    ModuleSymbol& SemanticAnalyzer::queryAsModuleSymbol(SymbolId id)
    {
        return std::get<ModuleSymbol>(querySymbol(id).data);
    }

    TypeParameterSymbol& SemanticAnalyzer::queryAsTypeParameterSymbol(SymbolId id)
    {
        return std::get<TypeParameterSymbol>(querySymbol(id).data);
    }

    VariableSymbol& SemanticAnalyzer::queryAsVariableSymbol(SymbolId id)
    {
        return std::get<VariableSymbol>(querySymbol(id).data);
    }

    ExecutableSymbol& SemanticAnalyzer::queryAsExecutableSymbol(SymbolId id)
    {
        return std::get<ExecutableSymbol>(querySymbol(id).data);
    }

    LabelSymbol& SemanticAnalyzer::queryAsLabelSymbol(SymbolId id)
    {
        return std::get<LabelSymbol>(querySymbol(id).data);
    }

    SymbolId SemanticAnalyzer::findTypeByCanonicalName(ustr_view canonicalName) const
    {
        const auto entry = result.classes.find(ustr(canonicalName));
        return entry == result.classes.end() ? SymbolId::Invalid : entry->second;
    }

    const LocatedClassFile* SemanticAnalyzer::readClassFile(ustr_view internalName)
    {
        return classpathReader.readClass(internalName);
    }

    SymbolId SemanticAnalyzer::findExternalType(ustr_view internalName) const
    {
        const auto entry = externalTypes.find(ustr(internalName));
        return entry == externalTypes.end() ? SymbolId::Invalid : entry->second;
    }

    SymbolId SemanticAnalyzer::addExternalType(ustr_view internalName, SymbolId id)
    {
        return externalTypes.try_emplace(ustr(internalName), id).first->second;
    }

    TypeDeclarationKind SemanticAnalyzer::typeDeclarationKind(const ast::TypeDecl& declaration)
    {
        if (dynamic_cast<const ast::ClassDecl*>(&declaration))
            return TypeDeclarationKind::Class;
        if (dynamic_cast<const ast::InterfaceDecl*>(&declaration))
            return TypeDeclarationKind::Interface;
        if (dynamic_cast<const ast::AnnotationDecl*>(&declaration))
            return TypeDeclarationKind::Annotation;
        if (dynamic_cast<const ast::EnumDecl*>(&declaration))
            return TypeDeclarationKind::Enum;
        if (dynamic_cast<const ast::RecordDecl*>(&declaration))
            return TypeDeclarationKind::Record;
        throw std::logic_error("Unknown type declaration kind");
    }

    TypeId SemanticAnalyzer::typePrimitive(PrimitiveType type)
    {
        switch (type)
        {
            case PrimitiveType::Boolean:
                return typeBoolean();
            case PrimitiveType::Char:
                return typeChar();
            case PrimitiveType::Byte:
                return typeByte();
            case PrimitiveType::Short:
                return typeShort();
            case PrimitiveType::Int:
                return typeInt();
            case PrimitiveType::Long:
                return typeLong();
            case PrimitiveType::Float:
                return typeFloat();
            case PrimitiveType::Double:
                return typeDouble();
        }
        return TypeId::Invalid;
    }

    SymbolId SemanticAnalyzer::addTypeDeclaration(ScopeNames& names, const ast::TypeDecl& declaration,
                                                  SourceUnitId unitId, SymbolId owner, ScopeId parentScope,
                                                  TypeSymbol type)
    {
        type.kind = typeDeclarationKind(declaration);
        const ScopeId typeScope = addScope(ScopeRecord{
            .kind = ScopeKind::Type,
            .parent = parentScope
        });
        type.memberScope = typeScope;

        SymbolRecord symbol{
            .name = declaration.name,
            .owner = owner,
            .origin = SourceDeclaration{.unit = unitId, .node = &declaration},
            .data = smove(type)
        };
        for (const auto& modifier : declaration.modifiers)
        {
            if (modifier.flagType)
            {
                symbol.modifiers.push_back(*modifier.flagType);
            }
        }

        const SymbolId typeId = addDeclaration(names, declaration, smove(symbol));
        queryScope(typeScope).owner = typeId;
        result.introducedScopes.emplace(&declaration, typeScope);
        result.classes.try_emplace(queryAsTypeSymbol(typeId).canonicalName, typeId);
        sourceTypesByBinaryName.try_emplace(queryAsTypeSymbol(typeId).binaryName, typeId);

        checkDuplicateDeclaration(names.at(declaration.name), unitId, declaration.range);

        std::span<const ast::GenericParameter> parameters;
        if (const auto* classNode = dynamic_cast<const ast::ClassDecl*>(&declaration))
        {
            parameters = classNode->typeParameters;
        } else if (const auto* interfaceNode = dynamic_cast<const ast::InterfaceDecl*>(&declaration))
        {
            parameters = interfaceNode->typeParameters;
        } else if (const auto* recordNode = dynamic_cast<const ast::RecordDecl*>(&declaration))
        {
            parameters = recordNode->typeParameters;
        }

        auto& typeParameters = queryAsTypeSymbol(typeId).typeParameters;
        auto& typeNames = queryScope(typeScope).types;
        for (const auto& parameter : parameters)
        {
            const SymbolId parameterId = addDeclaration(typeNames, parameter, SymbolRecord{
                                                            .name = parameter.name,
                                                            .owner = typeId,
                                                            .origin = SourceDeclaration{
                                                                .unit = unitId,
                                                                .node = &parameter
                                                            },
                                                            .data = TypeParameterSymbol{}
                                                        });
            typeParameters.push_back(parameterId);
            checkDuplicateDeclaration(typeNames.at(parameter.name), unitId, parameter.range);
        }
        return typeId;
    }

    std::unordered_map<SourceUnitId, SourceUnit>& SemanticAnalyzer::sourceUnits()
    {
        return result.sourceUnits;
    }

    std::unordered_map<ustr, SymbolId>& SemanticAnalyzer::packages()
    {
        return result.packages;
    }

    std::unordered_map<const ast::ASTNode*, SymbolId>& SemanticAnalyzer::declarations()
    {
        return result.declarations;
    }

    const ExpressionInfo* SemanticAnalyzer::findConstantExpr(const ast::Expr& expr) const
    {
        const auto it = result.expressions.find(&expr);
        if (it == result.expressions.end() || !it->second.constantValue)
        {
            return nullptr;
        }
        return &it->second;
    }
}
