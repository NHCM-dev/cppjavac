#include "SemanticResult.h"

#include "main/util/DataUtil.h"
#include <stdexcept>

namespace javac::semantic
{
    template<class Map, class Key>
    static const typename Map::mapped_type* findEntry(const Map& map, const Key& key)
    {
        const auto entry = map.find(key);
        return entry == map.end() ? nullptr : &entry->second;
    }

    template<class T>
    static const T& requireEntry(const T* entry, const char* message)
    {
        if (!entry)
        {
            throw std::logic_error(message);
        }
        return *entry;
    }

    template<class Id, class Map, class Key>
    static opt<Id> findId(const Map& map, const Key& key)
    {
        const auto* id = findEntry(map, key);
        return id && *id != Id::Invalid ? opt<Id>{*id} : std::nullopt;
    }

    const SymbolRecord* SemanticResult::findSymbol(SymbolId key) const
    {
        return findEntry(symbols, key);
    }

    const SymbolRecord& SemanticResult::requireSymbol(SymbolId key) const
    {
        return requireEntry(findSymbol(key), "Missing semantic Symbol");
    }

    const TypeRecord* SemanticResult::findType(TypeId key) const
    {
        return findEntry(types, key);
    }

    const TypeRecord& SemanticResult::requireType(TypeId key) const
    {
        return requireEntry(findType(key), "Missing semantic Type");
    }

    const ScopeRecord* SemanticResult::findScope(ScopeId key) const
    {
        return findEntry(scopes, key);
    }

    const ScopeRecord& SemanticResult::requireScope(ScopeId key) const
    {
        return requireEntry(findScope(key), "Missing semantic Scope");
    }

    const SourceUnit* SemanticResult::findSourceUnit(SourceUnitId key) const
    {
        return findEntry(sourceUnits, key);
    }

    const SourceUnit& SemanticResult::requireSourceUnit(SourceUnitId key) const
    {
        return requireEntry(findSourceUnit(key), "Missing semantic SourceUnit");
    }

    const ExpressionInfo* SemanticResult::findExpression(const ast::Expr& key) const
    {
        return findEntry(expressions, &key);
    }

    const ExpressionInfo& SemanticResult::requireExpression(const ast::Expr& key) const
    {
        return requireEntry(findExpression(key), "Missing semantic Expression");
    }

    const InvocationInfo* SemanticResult::findInvocation(const ast::ASTNode& key) const
    {
        return findEntry(invocations, &key);
    }

    const InvocationInfo& SemanticResult::requireInvocation(const ast::ASTNode& key) const
    {
        return requireEntry(findInvocation(key), "Missing semantic Invocation");
    }

    opt<SymbolId> SemanticResult::findDeclarationId(const ast::ASTNode& node) const
    {
        return findId<SymbolId>(declarations, &node);
    }

    SymbolId SemanticResult::requireDeclarationId(const ast::ASTNode& node) const
    {
        const auto id = findDeclarationId(node);
        if (!id)
        {
            throw std::logic_error("Missing AST binding: Declaration");
        }
        return *id;
    }

    opt<SymbolId> SemanticResult::findReferenceId(const ast::ASTNode& node) const
    {
        return findId<SymbolId>(references, &node);
    }

    SymbolId SemanticResult::requireReferenceId(const ast::ASTNode& node) const
    {
        const auto id = findReferenceId(node);
        if (!id)
        {
            throw std::logic_error("Missing AST binding: Reference");
        }
        return *id;
    }

    opt<TypeId> SemanticResult::findWrittenTypeId(const ast::TypeNode& node) const
    {
        return findId<TypeId>(writtenTypes, &node);
    }

    TypeId SemanticResult::requireWrittenTypeId(const ast::TypeNode& node) const
    {
        const auto id = findWrittenTypeId(node);
        if (!id)
        {
            throw std::logic_error("Missing AST binding: WrittenType");
        }
        return *id;
    }

    opt<ScopeId> SemanticResult::findIntroducedScopeId(const ast::ASTNode& node) const
    {
        return findId<ScopeId>(introducedScopes, &node);
    }

    ScopeId SemanticResult::requireIntroducedScopeId(const ast::ASTNode& node) const
    {
        const auto id = findIntroducedScopeId(node);
        if (!id)
        {
            throw std::logic_error("Missing AST binding: IntroducedScope");
        }
        return *id;
    }

    const TypeSymbol* SemanticResult::findTypeSymbol(SymbolId id) const
    {
        const auto* symbol = findSymbol(id);
        return symbol ? std::get_if<TypeSymbol>(&symbol->data) : nullptr;
    }

    const TypeSymbol& SemanticResult::requireTypeSymbol(SymbolId id) const
    {
        return requireEntry(findTypeSymbol(id), "Expected semantic TypeSymbol");
    }

    const VariableSymbol* SemanticResult::findVariable(SymbolId id) const
    {
        const auto* symbol = findSymbol(id);
        return symbol ? std::get_if<VariableSymbol>(&symbol->data) : nullptr;
    }

    const VariableSymbol& SemanticResult::requireVariable(SymbolId id) const
    {
        return requireEntry(findVariable(id), "Expected semantic VariableSymbol");
    }

    const ExecutableSymbol* SemanticResult::findExecutable(SymbolId id) const
    {
        const auto* symbol = findSymbol(id);
        return symbol ? std::get_if<ExecutableSymbol>(&symbol->data) : nullptr;
    }

    const ExecutableSymbol& SemanticResult::requireExecutable(SymbolId id) const
    {
        return requireEntry(findExecutable(id), "Expected semantic ExecutableSymbol");
    }

    const TypeParameterSymbol* SemanticResult::findTypeParameter(SymbolId id) const
    {
        const auto* symbol = findSymbol(id);
        return symbol ? std::get_if<TypeParameterSymbol>(&symbol->data) : nullptr;
    }

    const TypeParameterSymbol& SemanticResult::requireTypeParameter(SymbolId id) const
    {
        return requireEntry(findTypeParameter(id), "Expected semantic TypeParameterSymbol");
    }

    const PackageSymbol* SemanticResult::findPackage(SymbolId id) const
    {
        const auto* symbol = findSymbol(id);
        return symbol ? std::get_if<PackageSymbol>(&symbol->data) : nullptr;
    }

    const PackageSymbol& SemanticResult::requirePackage(SymbolId id) const
    {
        return requireEntry(findPackage(id), "Expected semantic PackageSymbol");
    }

    const ModuleSymbol* SemanticResult::findModule(SymbolId id) const
    {
        const auto* symbol = findSymbol(id);
        return symbol ? std::get_if<ModuleSymbol>(&symbol->data) : nullptr;
    }

    const ModuleSymbol& SemanticResult::requireModule(SymbolId id) const
    {
        return requireEntry(findModule(id), "Expected semantic ModuleSymbol");
    }

    const SymbolRecord& SemanticResult::requireDeclaredSymbol(const ast::ASTNode& node) const
    {
        return requireSymbol(requireDeclarationId(node));
    }

    const SymbolRecord& SemanticResult::requireReferencedSymbol(const ast::ASTNode& node) const
    {
        return requireSymbol(requireReferenceId(node));
    }

    const TypeSymbol& SemanticResult::requireDeclaredTypeSymbol(TypeId id) const
    {
        const auto* declared = std::get_if<DeclaredType>(&requireType(id));
        return requireTypeSymbol(requireEntry(declared, "Expected a declared type").declaration);
    }

    const TypeSymbol& SemanticResult::requireOwningType(const SymbolRecord& member) const
    {
        return requireTypeSymbol(member.owner);
    }

    const VariableSymbol& SemanticResult::requireParameter(const ExecutableSymbol& executable, std::size_t index) const
    {
        return requireVariable(executable.parameters.at(index));
    }

    TypeId SemanticResult::requireExpressionType(const ast::Expr& expr) const
    {
        const TypeId type = requireExpression(expr).type;
        if (type == TypeId::Invalid)
        {
            throw std::logic_error("Expression has no resolved type");
        }
        return type;
    }

    opt<ResolvedExecutableCall> SemanticResult::findExecutableCall(const ast::ASTNode& node) const
    {
        const auto* invocation = findInvocation(node);
        const auto* target = invocation ? std::get_if<SymbolId>(&invocation->target) : nullptr;
        const auto* symbol = target && *target != SymbolId::Invalid ? findSymbol(*target) : nullptr;
        const auto* executable = symbol ? std::get_if<ExecutableSymbol>(&symbol->data) : nullptr;
        const auto* owner = executable ? findTypeSymbol(symbol->owner) : nullptr;
        if (!owner)
        {
            return std::nullopt;
        }
        return ResolvedExecutableCall{*target, *invocation, *symbol, *executable, *owner};
    }

    ResolvedExecutableCall SemanticResult::requireExecutableCall(const ast::ASTNode& node) const
    {
        const auto call = findExecutableCall(node);
        if (!call)
        {
            throw std::logic_error("Expected an invocation resolved to a method or constructor");
        }
        return *call;
    }

    bool ResolvedExecutableCall::isStatic() const
    {
        return jcutils::contains(symbol.modifiers, FlagType::Static);
    }

    bool ResolvedExecutableCall::isConstructor() const noexcept
    {
        return executable.kind == ExecutableKind::Constructor;
    }

    bool ResolvedExecutableCall::isInterfaceOwner() const noexcept
    {
        return owner.kind == TypeDeclarationKind::Interface || owner.kind == TypeDeclarationKind::Annotation;
    }
}
