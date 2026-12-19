#include "SemanticBinder.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace javac
{
    namespace
    {
        using namespace symbolic;
        using semantic::SymbolId;
        using semantic::TypeId;

        class TreeBinder
        {
        public:
            explicit TreeBinder(const semantic::SemanticResult& semantics) : semantics(semantics) {}
            Node bind(const ast::ASTNode& node, std::string_view role = {});

        private:
            const semantic::SemanticResult& semantics;
            std::unordered_map<const ast::ASTNode*, NodeId> nodeIds;
            NodeId breakTarget = NodeId::Invalid;
            NodeId continueTarget = NodeId::Invalid;
            NodeId yieldTarget = NodeId::Invalid;
            NodeId updateTarget = NodeId::Invalid;

            NodeId id(const ast::ASTNode* node);
            Node metadata(const ast::ASTNode& node, std::string_view role);
            void name(Node& tree, const ustr& value);
            NodeId labeledTarget(const Node& tree, bool continueLoop);
            bool resolveReference(Node& tree, const ast::ASTNode& node);
            template<class T> void fields(Node&, const T&) {}
#include "_BinderFieldDecls.inc"

            template<class T> void add(Node& tree, std::string_view role, const T& value)
            {
                if constexpr (std::is_base_of_v<ast::ASTNode, T>)
                    tree.children.push_back(bind(value, role));
                else if constexpr (std::is_enum_v<T>)
                    tree.properties.push_back({role, value});
                else
                    tree.properties.push_back({role, ConstantValue{value}});
            }

            template<class T> void add(Node& tree, std::string_view role, const uptr<T>& value)
            {
                if (value)
                    add(tree, role, *value);
            }

            template<class T> void add(Node& tree, std::string_view role, const opt<T>& value)
            {
                if (value)
                    add(tree, role, *value);
            }

            template<class T> void add(Node& tree, std::string_view role, const std::vector<T>& values)
            {
                for (const auto& value : values)
                    add(tree, role, value);
            }
        };

        NodeId TreeBinder::id(const ast::ASTNode* node)
        {
            if (!node)
                return NodeId::Invalid;
            return nodeIds.try_emplace(node, NodeId{static_cast<std::uint32_t>(nodeIds.size() + 1)}).first->second;
        }

        Dispatch dispatch(const semantic::SemanticResult& semantics, const ast::ASTNode& node,
            const semantic::InvocationInfo& invocation)
        {
            const auto* method = std::get_if<SymbolId>(&invocation.target);
            if (!method)
                return Dispatch::ArrayConstructor;
            const auto& symbol = semantics.requireSymbol(*method);
            const auto flags = [&](FlagType flag)
            {
                return std::ranges::find(symbol.modifiers, flag) != symbol.modifiers.end();
            };
            if (flags(FlagType::Static))
                return Dispatch::Static;
            if (semantics.requireExecutable(*method).kind == semantic::ExecutableKind::Constructor || flags(FlagType::Private))
                return Dispatch::Special;
            if (const auto* call = dynamic_cast<const ast::CallExpr*>(&node))
            {
                const auto* access = dynamic_cast<const ast::MemberAccessExpr*>(call->callee.get());
                if (access && dynamic_cast<const ast::SuperExpr*>(access->receiver.get()))
                    return Dispatch::Special;
            }
            const auto kind = semantics.requireTypeSymbol(symbol.owner).kind;
            return kind == semantic::TypeDeclarationKind::Interface || kind == semantic::TypeDeclarationKind::Annotation
                ? Dispatch::Interface : Dispatch::Virtual;
        }

        Node TreeBinder::metadata(const ast::ASTNode& node, std::string_view role)
        {
            Node tree{.kind = NodeKind::EmptyDecl, .id = id(&node), .role = role, .range = node.range};
            tree.declaration = semantics.findDeclarationId(node).value_or(SymbolId::Invalid);
            tree.reference = semantics.findReferenceId(node).value_or(SymbolId::Invalid);
            tree.scope = semantics.findIntroducedScopeId(node).value_or(semantic::ScopeId::Invalid);
            if (const auto lookup = semantics.lookupContexts.find(&node); lookup != semantics.lookupContexts.end())
                tree.lookup = lookup->second;
            if (const auto* invocation = semantics.findInvocation(node))
            {
                tree.invocation = *invocation;
                // Constructor declarations may still carry the analyzer's implicit super binding.
                if (dynamic_cast<const ast::Expr*>(&node) || dynamic_cast<const ast::ConstructorCallStatement*>(&node))
                    tree.dispatch = dispatch(semantics, node, *invocation);
                else
                    tree.invocation.reset();
            }
            if (const auto* variable = semantics.findVariable(tree.declaration))
            {
                tree.type = variable->type;
                tree.constantValue = variable->constantValue;
            }
            if (const auto* method = semantics.findExecutable(tree.declaration))
                tree.type = method->returnType;
            if (const auto* written = dynamic_cast<const ast::TypeNode*>(&node))
                tree.type = semantics.findWrittenTypeId(*written).value_or(TypeId::Invalid);
            if (const auto* value = dynamic_cast<const ast::Expr*>(&node))
            {
                if (const auto* expression = semantics.findExpression(*value))
                {
                    tree.type = expression->type;
                    tree.targetType = expression->targetType;
                    tree.constantValue = expression->constantValue;
                }
                if (const auto access = semantics.privateFieldAccesses.find(value); access != semantics.privateFieldAccesses.end())
                    tree.fieldAccessors = access->second;
            }
            return tree;
        }

        void TreeBinder::name(Node& tree, const ustr& value)
        {
            if (tree.reference == SymbolId::Invalid && tree.declaration == SymbolId::Invalid)
                add(tree, "Name", value);
        }

        NodeId TreeBinder::labeledTarget(const Node& tree, bool continueLoop)
        {
            const auto* symbol = semantics.findSymbol(tree.reference);
            const auto* source = symbol ? std::get_if<semantic::SourceDeclaration>(&symbol->origin) : nullptr;
            const auto* label = source ? dynamic_cast<const ast::LabeledStatement*>(source->node) : nullptr;
            return id(continueLoop && label ? label->statement.get() : label);
        }

        bool TreeBinder::resolveReference(Node& tree, const ast::ASTNode& node)
        {
            if (!dynamic_cast<const ast::NameExpr*>(&node) && !dynamic_cast<const ast::MemberAccessExpr*>(&node))
                return false;
            if (semantics.findTypeSymbol(tree.reference))
            {
                // A qualified type used as a receiver is one resolved name, not a chain of value accesses.
                tree.kind = NodeKind::TypeReference;
                return true;
            }
            if (const auto* member = dynamic_cast<const ast::MemberAccessExpr*>(&node);
                member && tree.reference == SymbolId::Invalid && member->name == u"length")
            {
                const auto* receiver = semantics.findExpression(*member->receiver);
                const auto* type = receiver ? semantics.findType(receiver->type) : nullptr;
                if (type && std::holds_alternative<semantic::ArrayType>(*type))
                {
                    tree.kind = NodeKind::ArrayLength;
                    add(tree, "Receiver", member->receiver);
                    return true;
                }
            }
            return false;
        }

        Node TreeBinder::bind(const ast::ASTNode& node, std::string_view role)
        {
            Node tree = metadata(node, role);
            if (resolveReference(tree, node))
                return tree;

            const auto previousBreak = breakTarget;
            const auto previousContinue = continueTarget;
            const auto previousYield = yieldTarget;
            const auto previousUpdate = updateTarget;
            if (dynamic_cast<const ast::ForStatement*>(&node) || dynamic_cast<const ast::WhileStatement*>(&node)
                || dynamic_cast<const ast::DoWhileStatement*>(&node))
                breakTarget = continueTarget = tree.id;
            else if (dynamic_cast<const ast::SwitchStatement*>(&node))
                breakTarget = tree.id;
            else if (dynamic_cast<const ast::SwitchExpr*>(&node))
                yieldTarget = tree.id;
            else if (dynamic_cast<const ast::UpdateExpr*>(&node))
                updateTarget = tree.id;

            if (const auto* jump = dynamic_cast<const ast::BreakStatement*>(&node))
                tree.flowTarget = jump->label ? labeledTarget(tree, false) : breakTarget;
            else if (const auto* jump = dynamic_cast<const ast::ContinueStatement*>(&node))
                tree.flowTarget = jump->label ? labeledTarget(tree, true) : continueTarget;
            else if (dynamic_cast<const ast::GotoStatement*>(&node))
                tree.flowTarget = labeledTarget(tree, false);
            else if (dynamic_cast<const ast::YieldStatement*>(&node))
                tree.flowTarget = yieldTarget;
            else if (dynamic_cast<const ast::UpdateValueExpr*>(&node))
                tree.flowTarget = updateTarget;
            else if (const auto* init = dynamic_cast<const ast::InstanceInitStatement*>(&node))
                tree.flowTarget = id(init->body);

            const auto& kind = typeid(node);
            bool matched = false;
#define SYMBOLIC_NODE(name) \
            if (kind == typeid(ast::name)) \
            { \
                tree.kind = NodeKind::name; \
                fields(tree, static_cast<const ast::name&>(node)); \
                matched = true; \
            } else
#include "SymbolicSyntaxNodes.inc"
#undef SYMBOLIC_NODE
            {}
            if (!matched)
                throw std::logic_error("AST node reached SemanticBinder without lowering: " + std::string(kind.name()));

            breakTarget = previousBreak;
            continueTarget = previousContinue;
            yieldTarget = previousYield;
            updateTarget = previousUpdate;
            return tree;
        }

#include "_BinderFields.inc"

        ustr qualifiedName(const semantic::SemanticResult& semantics, SymbolId id)
        {
            const auto* record = semantics.findSymbol(id);
            if (!record)
                return {};
            if (const auto* type = semantics.findTypeSymbol(id))
                return type->canonicalName;
            if (const auto* package = semantics.findPackage(id))
                return package->qualifiedName;
            const auto outer = qualifiedName(semantics, record->owner);
            if (outer.empty())
                return record->name;
            return outer + u'.' + record->name;
        }
    }

    symbolic::SymbolicAST SemanticBinder::bind(const LoweringResult& lowered)
    {
        const auto& semantics = lowered.semanticResult;
        symbolic::SymbolicAST result{
            .types = semantics.types, .enclosingClasses = semantics.enclosingClasses, .targetLevel = lowered.targetLevel
        };
        for (const auto& [id, record] : semantics.symbols)
        {
            symbolic::Symbol symbol{.name = record.name, .qualifiedName = qualifiedName(semantics, id),
                .owner = record.owner, .modifiers = record.modifiers, .data = record.data};
            if (const auto* declaration = std::get_if<semantic::SourceDeclaration>(&record.origin))
            {
                if (const auto* unit = semantics.findSourceUnit(declaration->unit))
                    symbol.file = unit->file;
            } else if (const auto* declaration = std::get_if<semantic::ClassFileDeclaration>(&record.origin))
            {
                symbol.file = declaration->file;
            }
            result.symbols.emplace(id, smove(symbol));
        }
        for (const auto& [id, scope] : semantics.scopes)
            result.scopes.emplace(id, symbolic::Scope{scope.kind, scope.parent, scope.owner, scope.staticContext,
                scope.suppressesExceptions, scope.caughtExceptions, scope.thrownExceptions});

        std::unordered_map<const ast::CompilationUnit*, const semantic::SourceUnit*> units;
        for (const auto& [id, unit] : semantics.sourceUnits)
            units.emplace(unit.tree, &unit);

        TreeBinder binder(semantics);
        for (const auto& [file, parsed] : lowered.parserResults)
        {
            const auto* source = units.at(&parsed.compilationUnit);
            auto tree = binder.bind(parsed.compilationUnit);
            for (auto& node : tree.children)
            {
                if (node.kind == symbolic::NodeKind::PackageDecl)
                    node.declaration = source->package;
                else if (node.kind == symbolic::NodeKind::ModuleDecl)
                    node.declaration = source->module;
            }
            result.units.emplace(file, symbolic::CompilationUnit{source->package, source->module, smove(tree)});
        }
        return result;
    }
}
