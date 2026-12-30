#include "SemanticBinder.h"

#include <algorithm>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include "main/ast/astdefs/ASTVisitor.h"
#include "main/util/DataUtil.h"

namespace javac
{
    namespace
    {
        using namespace symbolic;

        // Enter a loop, switch, or update while binding its children and restore the outer target on exit.
        class Restore
        {
        public:
            Restore(NodeId& slot, NodeId value) : slot(slot), previous(std::exchange(slot, value)) {}
            ~Restore() { slot = previous; }
            Restore(const Restore&) = delete;
            Restore& operator=(const Restore&) = delete;

        private:
            NodeId& slot;
            NodeId previous;
        };

        class TreeBinder
        {
        public:
            TreeBinder(const semantic::SemanticResult& semantics, const SymbolicAST& result)
                : semantics(semantics), result(result) {}

            CompilationUnit bindUnit(const ast::CompilationUnit& unit, const semantic::SourceUnit& source);
            void linkInitializers();

        private:
            const semantic::SemanticResult& semantics;
            const SymbolicAST& result;
            std::uint32_t nextNode = 1;
            std::unordered_map<const ast::Statement*, NodeId> statementIds;
            std::unordered_map<const ast::BlockStatement*, BlockStatement*> blocks;
            std::vector<std::pair<InstanceInitStatement*, const ast::BlockStatement*>> sharedInitializers;
            NodeId breakTarget = NodeId::Invalid;
            NodeId continueTarget = NodeId::Invalid;
            NodeId yieldTarget = NodeId::Invalid;
            NodeId updateTarget = NodeId::Invalid;

            NodeId statementId(const ast::Statement* node);
            NodeId labeledTarget(const ast::ASTNode& node, bool continueLoop);
            const Symbol* symbol(SymbolId id) const;
            template<class Target, class Source>
            void metadata(Target& tree, const Source& node);
            void bindInvocation(Invocable& tree, const ast::ASTNode& node);
            void bindExpression(Expr& tree, const ast::Expr& node);
            uptr<Expr> bind(const ast::Expr& node);
            uptr<Statement> bind(const ast::Statement& node);
            uptr<Decl> bind(const ast::Decl& node);
            uptr<Pattern> bind(const ast::Pattern& node);

            void bindFields(FieldDecl& tree, const ast::FieldDecl& node);
            void bindFields(AnnotationDecl& tree, const ast::AnnotationDecl& node);
            void bindFields(AnnotationArg& tree, const ast::AnnotationArg& node);
            void bindFields(Annotation& tree, const ast::Annotation& node);
            void bindFields(ModifierFlag& tree, const ast::ModifierFlag& node);
            void bindFields(ArrayDimension& tree, const ast::ArrayDimension& node);
            void bindFields(TypeNode& tree, const ast::TypeNode& node);
            void bindTypePaths(TypeNode& tree, const ast::TypeNode& node, const TypePath& prefix);
            std::size_t nestingDepth(const Symbol* type) const;
            void bindFields(GenericParameter& tree, const ast::GenericParameter& node);
            void bindFields(VariableDeclarator& tree, const ast::VariableDeclarator& node);
            void bindFields(VariableDecl& tree, const ast::VariableDecl& node);
            void bindFields(TypePattern& tree, const ast::TypePattern& node);
            void bindFields(RecordPattern& tree, const ast::RecordPattern& node);
            void bindFields(PackageDecl& tree, const ast::PackageDecl& node);
            void bindFields(ModuleDirective& tree, const ast::ModuleDirective& node);
            void bindFields(ModuleDecl& tree, const ast::ModuleDecl& node);
            void bindFields(CompilationUnit& tree, const ast::CompilationUnit& node);
            void bindFields(ParameterDecl& tree, const ast::ParameterDecl& node);
            void bindFields(ReceiverParameter& tree, const ast::ReceiverParameter& node);
            void bindFields(MethodDecl& tree, const ast::MethodDecl& node);
            void bindFields(ConstructorDecl& tree, const ast::ConstructorDecl& node);
            void bindFields(InitializerDecl& tree, const ast::InitializerDecl& node);
            void bindFields(ClassDecl& tree, const ast::ClassDecl& node);
            void bindFields(InterfaceDecl& tree, const ast::InterfaceDecl& node);
            void bindFields(EnumDecl& tree, const ast::EnumDecl& node);
            void bindFields(RecordComponent& tree, const ast::RecordComponent& node);
            void bindFields(RecordDecl& tree, const ast::RecordDecl& node);
            void bindFields(BlockStatement& tree, const ast::BlockStatement& node);
            void bindFields(DeclStatement& tree, const ast::DeclStatement& node);
            void bindFields(ExprStatement& tree, const ast::ExprStatement& node);
            void bindFields(ConstructorCallStatement& tree, const ast::ConstructorCallStatement& node);
            void bindFields(ReturnStatement& tree, const ast::ReturnStatement& node);
            void bindFields(IfStatement& tree, const ast::IfStatement& node);
            void bindFields(WhileStatement& tree, const ast::WhileStatement& node);
            void bindFields(DoWhileStatement& tree, const ast::DoWhileStatement& node);
            void bindFields(ForStatement& tree, const ast::ForStatement& node);
            void bindFields(LabeledStatement& tree, const ast::LabeledStatement& node);
            void bindFields(BreakStatement& tree, const ast::BreakStatement& node);
            void bindFields(ContinueStatement& tree, const ast::ContinueStatement& node);
            void bindFields(GotoStatement& tree, const ast::GotoStatement& node);
            void bindFields(SynchronizedStatement& tree, const ast::SynchronizedStatement& node);
            void bindFields(CatchClause& tree, const ast::CatchClause& node);
            void bindFields(TryStatement& tree, const ast::TryStatement& node);
            void bindFields(ThrowStatement& tree, const ast::ThrowStatement& node);
            void bindFields(SwitchLabel& tree, const ast::SwitchLabel& node);
            void bindFields(SwitchCase& tree, const ast::SwitchCase& node);
            void bindFields(SwitchStatement& tree, const ast::SwitchStatement& node);
            void bindFields(YieldStatement& tree, const ast::YieldStatement& node);
            void bindFields(ArithmeticExpr& tree, const ast::ArithmeticExpr& node);
            void bindFields(AssignExpr& tree, const ast::AssignExpr& node);
            void bindFields(UpdateExpr& tree, const ast::UpdateExpr& node);
            void bindFields(CompareExpr& tree, const ast::CompareExpr& node);
            void bindFields(LogicalExpr& tree, const ast::LogicalExpr& node);
            void bindFields(BitwiseExpr& tree, const ast::BitwiseExpr& node);
            void bindFields(ShiftExpr& tree, const ast::ShiftExpr& node);
            void bindFields(UnaryExpr& tree, const ast::UnaryExpr& node);
            void bindFields(ConditionalExpr& tree, const ast::ConditionalExpr& node);
            void bindFields(NameExpr& tree, const ast::NameExpr& node);
            void bindFields(ParenExpr& tree, const ast::ParenExpr& node);
            void bindFields(ThisExpr& tree, const ast::ThisExpr& node);
            void bindFields(SuperExpr& tree, const ast::SuperExpr& node);
            void bindFields(MemberAccessExpr& tree, const ast::MemberAccessExpr& node);
            void bindFields(ArrayAccessExpr& tree, const ast::ArrayAccessExpr& node);
            void bindFields(CallExpr& tree, const ast::CallExpr& node);
            void bindFields(NewExpr& tree, const ast::NewExpr& node);
            void bindFields(ArrayInitializerExpr& tree, const ast::ArrayInitializerExpr& node);
            void bindFields(ArrayDimensionExpr& tree, const ast::ArrayDimensionExpr& node);
            void bindFields(NewArrayExpr& tree, const ast::NewArrayExpr& node);
            void bindFields(ClassLiteralExpr& tree, const ast::ClassLiteralExpr& node);
            void bindFields(CastExpr& tree, const ast::CastExpr& node);
            void bindFields(InstanceOfExpr& tree, const ast::InstanceOfExpr& node);
            void bindFields(SwitchExpr& tree, const ast::SwitchExpr& node);
            void bindFields(IntExpr& tree, const ast::IntExpr& node);
            void bindFields(LongExpr& tree, const ast::LongExpr& node);
            void bindFields(FloatExpr& tree, const ast::FloatExpr& node);
            void bindFields(DoubleExpr& tree, const ast::DoubleExpr& node);
            void bindFields(CharExpr& tree, const ast::CharExpr& node);
            void bindFields(ShortExpr& tree, const ast::ShortExpr& node);
            void bindFields(ByteExpr& tree, const ast::ByteExpr& node);
            void bindFields(BooleanExpr& tree, const ast::BooleanExpr& node);
            void bindFields(StringExpr& tree, const ast::StringExpr& node);
            void bindFields(ConversionExpr& tree, const ast::ConversionExpr& node);
            void bindFields(InstanceInitStatement& tree, const ast::InstanceInitStatement& node);
            void bindFields(UpdateValueExpr& tree, const ast::UpdateValueExpr& node);
            void bindFields(Node&, const ast::ASTNode&) {}

            template<class Result, class Source>
            uptr<Result> bindNode(const Source& node)
            {
                auto bound = makeUniq<Result>();
                metadata(*bound, node);
                bindFields(*bound, node);
                return bound;
            }

            template<class T> auto bindOptional(const uptr<T>& node)
            {
                return node ? bind(*node) : nullptr;
            }

            template<class T> auto bindOptional(const opt<T>& node)
            {
                return node ? bind(*node) : nullptr;
            }

            template<class T> auto bindOptional(const T& node)
            {
                return bind(node);
            }

            template<class Item> auto bindAll(const std::vector<Item>& source)
            {
                std::vector<decltype(bindOptional(std::declval<const Item&>()))> nodes;
                nodes.reserve(source.size());
                append(nodes, source);
                return nodes;
            }

            template<class Target, class Item>
            void append(std::vector<Target>& nodes, const std::vector<Item>& source)
            {
                for (const auto& item : source)
                    nodes.push_back(bindOptional(item));
            }

            uptr<Annotation> bind(const ast::Annotation& node) { return bindNode<Annotation>(node); }
            uptr<AnnotationArg> bind(const ast::AnnotationArg& node) { return bindNode<AnnotationArg>(node); }
            uptr<ModifierFlag> bind(const ast::ModifierFlag& node) { return bindNode<ModifierFlag>(node); }
            uptr<ArrayDimension> bind(const ast::ArrayDimension& node) { return bindNode<ArrayDimension>(node); }
            uptr<TypeNode> bind(const ast::TypeNode& node) { return bindNode<TypeNode>(node); }
            uptr<GenericParameter> bind(const ast::GenericParameter& node) { return bindNode<GenericParameter>(node); }
            uptr<VariableDeclarator> bind(const ast::VariableDeclarator& node) { return bindNode<VariableDeclarator>(node); }
            uptr<ModuleDirective> bind(const ast::ModuleDirective& node) { return bindNode<ModuleDirective>(node); }
            uptr<ReceiverParameter> bind(const ast::ReceiverParameter& node) { return bindNode<ReceiverParameter>(node); }
            uptr<RecordComponent> bind(const ast::RecordComponent& node) { return bindNode<RecordComponent>(node); }
            uptr<CatchClause> bind(const ast::CatchClause& node) { return bindNode<CatchClause>(node); }
            uptr<SwitchLabel> bind(const ast::SwitchLabel& node) { return bindNode<SwitchLabel>(node); }
            uptr<SwitchCase> bind(const ast::SwitchCase& node) { return bindNode<SwitchCase>(node); }
            uptr<ArrayDimensionExpr> bind(const ast::ArrayDimensionExpr& node) { return bindNode<ArrayDimensionExpr>(node); }
            uptr<BlockStatement> bind(const ast::BlockStatement& node) { return bindNode<BlockStatement>(node); }
            uptr<VariableDecl> bind(const ast::VariableDecl& node) { return bindNode<VariableDecl>(node); }
            uptr<ParameterDecl> bind(const ast::ParameterDecl& node) { return bindNode<ParameterDecl>(node); }
            uptr<PackageDecl> bind(const ast::PackageDecl& node) { return bindNode<PackageDecl>(node); }
            uptr<ModuleDecl> bind(const ast::ModuleDecl& node) { return bindNode<ModuleDecl>(node); }
            uptr<ArrayInitializerExpr> bind(const ast::ArrayInitializerExpr& node) { return bindNode<ArrayInitializerExpr>(node); }
        };

        NodeId TreeBinder::statementId(const ast::Statement* node)
        {
            if (!node)
                return NodeId::Invalid;
            const auto [entry, inserted] = statementIds.try_emplace(node, NodeId{nextNode});
            if (inserted)
                ++nextNode;
            return entry->second;
        }

        const Symbol* TreeBinder::symbol(SymbolId id) const
        {
            const auto found = result.symbols.find(id);
            return found == result.symbols.end() ? nullptr : &found->second;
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

        void TreeBinder::bindInvocation(Invocable& tree, const ast::ASTNode& node)
        {
            const auto* invocation = semantics.findInvocation(node);
            if (!invocation)
                return;
            Invocation resolved;
            if (const auto* target = std::get_if<SymbolId>(&invocation->target))
                resolved.target = symbol(*target);
            else
                resolved.arrayType = std::get<semantic::ArrayConstructorTarget>(invocation->target).arrayType;
            resolved.receiverType = invocation->receiverType;
            resolved.signature = invocation->signature;
            resolved.dispatch = dispatch(semantics, node, *invocation);
            tree.invocation = smove(resolved);
        }

        void TreeBinder::bindExpression(Expr& tree, const ast::Expr& node)
        {
            if (const auto* info = semantics.findExpression(node))
            {
                tree.type = info->type;
                tree.targetType = info->targetType;
                tree.constantValue = info->constantValue;
            }
            if (const auto lookup = semantics.lookupContexts.find(&node); lookup != semantics.lookupContexts.end())
                tree.lookup = lookup->second;
        }

        // bindNode knows the concrete target. Only query the semantic tables used by that node.
        template<class Target, class Source>
        void TreeBinder::metadata(Target& tree, const Source& node)
        {
            // Only statements can be referenced by label, including forward jumps.
            if constexpr (std::is_base_of_v<ast::Statement, Source>)
                tree.id = statementId(&node);
            else
                tree.id = NodeId{nextNode++};
            tree.range = node.range;
            tree.scope = semantics.findIntroducedScopeId(node).value_or(semantic::ScopeId::Invalid);
            if constexpr (std::is_base_of_v<NamedDeclaration, Target>)
            {
                tree.symbol = symbol(semantics.findDeclarationId(node).value_or(SymbolId::Invalid));
                if constexpr (std::is_base_of_v<VariableType, Target>)
                    if (tree.symbol)
                        if (const auto* variable = std::get_if<semantic::VariableSymbol>(&tree.symbol->data))
                            tree.type = variable->type;
            }
            if constexpr (std::is_base_of_v<Pattern, Target>)
                tree.accessor = symbol(semantics.findReferenceId(node).value_or(SymbolId::Invalid));
            if constexpr (std::is_base_of_v<Reference, Target> || std::is_base_of_v<Invocable, Target>)
                tree.reference = symbol(semantics.findReferenceId(node).value_or(SymbolId::Invalid));
            if constexpr (std::is_base_of_v<TypeDecl, Target>)
            {
                tree.implicitSuperConstructor = symbol(semantics.findReferenceId(node).value_or(SymbolId::Invalid));
                if (tree.symbol)
                    if (const auto enclosing = semantics.enclosingClasses.find(tree.symbol->id);
                        enclosing != semantics.enclosingClasses.end())
                    {
                        tree.outerField = symbol(enclosing->second.outerField);
                        for (const auto& [variable, field] : enclosing->second.captures)
                            tree.captures.push_back({symbol(variable), symbol(field)});
                    }
            }
            if constexpr (std::is_base_of_v<Invocable, Target>)
                bindInvocation(tree, node);
            if constexpr (std::is_base_of_v<Expr, Target>)
                bindExpression(tree, node);
            if constexpr (std::is_base_of_v<ValueReferenceExpr, Target>)
                if (const auto found = semantics.privateFieldAccesses.find(&node); found != semantics.privateFieldAccesses.end())
                {
                    tree.readAccessor = symbol(found->second.read);
                    tree.writeAccessor = symbol(found->second.write);
                }
        }

        NodeId TreeBinder::labeledTarget(const ast::ASTNode& node, bool continueLoop)
        {
            const auto* symbol = semantics.findSymbol(semantics.findReferenceId(node).value_or(SymbolId::Invalid));
            const auto* source = symbol ? std::get_if<semantic::SourceDeclaration>(&symbol->origin) : nullptr;
            const auto* label = source ? dynamic_cast<const ast::LabeledStatement*>(source->node) : nullptr;
            return statementId(continueLoop && label ? label->statement.get() : label);
        }

        void TreeBinder::linkInitializers()
        {
            for (const auto& [step, source] : sharedInitializers)
            {
                auto* initializer = blocks.at(source);
                initializer->isSharedInitializer = true;
                step->initializer = initializer;
            }
        }

        CompilationUnit TreeBinder::bindUnit(const ast::CompilationUnit& node, const semantic::SourceUnit& source)
        {
            CompilationUnit unit;
            metadata(unit, node);
            bindFields(unit, node);
            unit.package = symbol(source.package);
            unit.module = symbol(source.module);
            if (unit.packageDecl)
                unit.packageDecl->symbol = unit.package;
            if (unit.moduleDecl)
                unit.moduleDecl->symbol = unit.module;
            return unit;
        }

        uptr<Expr> TreeBinder::bind(const ast::Expr& syntax)
        {
            return ast::visitExpr(syntax, [this]<class T>(const T& node) -> uptr<Expr>
            {
                if constexpr (std::is_base_of_v<ast::NameExpr, T> || std::is_same_v<ast::MemberAccessExpr, T>)
                {
                    const auto reference = semantics.findReferenceId(node).value_or(SymbolId::Invalid);
                    if (semantics.findTypeSymbol(reference))
                        return bindNode<TypeReference>(node);
                    if constexpr (std::is_same_v<ast::MemberAccessExpr, T>)
                    {
                        if (reference == SymbolId::Invalid && node.name == u"length")
                        {
                            const auto* receiver = semantics.findExpression(*node.receiver);
                            const auto* type = receiver ? semantics.findType(receiver->type) : nullptr;
                            if (type && std::holds_alternative<semantic::ArrayType>(*type))
                            {
                                auto length = bindNode<ArrayLength>(node);
                                length->receiver = bindOptional(node.receiver);
                                return length;
                            }
                        }
                        return bindNode<MemberAccessExpr>(node);
                    }
                    else
                        return bindNode<NameExpr>(node);
                }
                if constexpr (std::is_same_v<T, ast::Annotation>) return bindNode<Annotation>(node);
                if constexpr (std::is_same_v<T, ast::ArithmeticExpr>) return bindNode<ArithmeticExpr>(node);
                if constexpr (std::is_same_v<T, ast::AssignExpr>) return bindNode<AssignExpr>(node);
                if constexpr (std::is_same_v<T, ast::UpdateExpr>) return bindNode<UpdateExpr>(node);
                if constexpr (std::is_same_v<T, ast::CompareExpr>) return bindNode<CompareExpr>(node);
                if constexpr (std::is_same_v<T, ast::LogicalExpr>) return bindNode<LogicalExpr>(node);
                if constexpr (std::is_same_v<T, ast::BitwiseExpr>) return bindNode<BitwiseExpr>(node);
                if constexpr (std::is_same_v<T, ast::ShiftExpr>) return bindNode<ShiftExpr>(node);
                if constexpr (std::is_same_v<T, ast::UnaryExpr>) return bindNode<UnaryExpr>(node);
                if constexpr (std::is_same_v<T, ast::ConditionalExpr>) return bindNode<ConditionalExpr>(node);
                if constexpr (std::is_same_v<T, ast::ParenExpr>) return bindNode<ParenExpr>(node);
                if constexpr (std::is_same_v<T, ast::ThisExpr>) return bindNode<ThisExpr>(node);
                if constexpr (std::is_same_v<T, ast::SuperExpr>) return bindNode<SuperExpr>(node);
                if constexpr (std::is_same_v<T, ast::ArrayAccessExpr>) return bindNode<ArrayAccessExpr>(node);
                if constexpr (std::is_same_v<T, ast::CallExpr>) return bindNode<CallExpr>(node);
                if constexpr (std::is_same_v<T, ast::NewExpr>) return bindNode<NewExpr>(node);
                if constexpr (std::is_same_v<T, ast::ArrayInitializerExpr>) return bindNode<ArrayInitializerExpr>(node);
                if constexpr (std::is_same_v<T, ast::NewArrayExpr>) return bindNode<NewArrayExpr>(node);
                if constexpr (std::is_same_v<T, ast::ClassLiteralExpr>) return bindNode<ClassLiteralExpr>(node);
                if constexpr (std::is_same_v<T, ast::CastExpr>) return bindNode<CastExpr>(node);
                if constexpr (std::is_same_v<T, ast::InstanceOfExpr>) return bindNode<InstanceOfExpr>(node);
                if constexpr (std::is_same_v<T, ast::SwitchExpr>) return bindNode<SwitchExpr>(node);
                if constexpr (std::is_same_v<T, ast::IntExpr>) return bindNode<IntExpr>(node);
                if constexpr (std::is_same_v<T, ast::LongExpr>) return bindNode<LongExpr>(node);
                if constexpr (std::is_same_v<T, ast::FloatExpr>) return bindNode<FloatExpr>(node);
                if constexpr (std::is_same_v<T, ast::DoubleExpr>) return bindNode<DoubleExpr>(node);
                if constexpr (std::is_same_v<T, ast::CharExpr>) return bindNode<CharExpr>(node);
                if constexpr (std::is_same_v<T, ast::ShortExpr>) return bindNode<ShortExpr>(node);
                if constexpr (std::is_same_v<T, ast::ByteExpr>) return bindNode<ByteExpr>(node);
                if constexpr (std::is_same_v<T, ast::BooleanExpr>) return bindNode<BooleanExpr>(node);
                if constexpr (std::is_same_v<T, ast::StringExpr>) return bindNode<StringExpr>(node);
                if constexpr (std::is_same_v<T, ast::NullExpr>) return bindNode<NullExpr>(node);
                if constexpr (std::is_same_v<T, ast::ConversionExpr>) return bindNode<ConversionExpr>(node);
                if constexpr (std::is_same_v<T, ast::UpdateValueExpr>) return bindNode<UpdateValueExpr>(node);
                throw std::logic_error("AST expr reached SemanticBinder without lowering: " + std::string(typeid(node).name()));
            });
        }

        uptr<Statement> TreeBinder::bind(const ast::Statement& syntax)
        {
            return ast::visitStatement(syntax, [this]<class T>(const T& node) -> uptr<Statement>
            {
                if constexpr (std::is_same_v<T, ast::BlockStatement>) return bindNode<BlockStatement>(node);
                if constexpr (std::is_same_v<T, ast::DeclStatement>) return bindNode<DeclStatement>(node);
                if constexpr (std::is_same_v<T, ast::ExprStatement>) return bindNode<ExprStatement>(node);
                if constexpr (std::is_same_v<T, ast::ConstructorCallStatement>) return bindNode<ConstructorCallStatement>(node);
                if constexpr (std::is_same_v<T, ast::ReturnStatement>) return bindNode<ReturnStatement>(node);
                if constexpr (std::is_same_v<T, ast::IfStatement>) return bindNode<IfStatement>(node);
                if constexpr (std::is_same_v<T, ast::WhileStatement>) return bindNode<WhileStatement>(node);
                if constexpr (std::is_same_v<T, ast::DoWhileStatement>) return bindNode<DoWhileStatement>(node);
                if constexpr (std::is_same_v<T, ast::ForStatement>) return bindNode<ForStatement>(node);
                if constexpr (std::is_same_v<T, ast::LabeledStatement>) return bindNode<LabeledStatement>(node);
                if constexpr (std::is_same_v<T, ast::BreakStatement>) return bindNode<BreakStatement>(node);
                if constexpr (std::is_same_v<T, ast::ContinueStatement>) return bindNode<ContinueStatement>(node);
                if constexpr (std::is_same_v<T, ast::GotoStatement>) return bindNode<GotoStatement>(node);
                if constexpr (std::is_same_v<T, ast::EmptyStatement>) return bindNode<EmptyStatement>(node);
                if constexpr (std::is_same_v<T, ast::SynchronizedStatement>) return bindNode<SynchronizedStatement>(node);
                if constexpr (std::is_same_v<T, ast::TryStatement>) return bindNode<TryStatement>(node);
                if constexpr (std::is_same_v<T, ast::ThrowStatement>) return bindNode<ThrowStatement>(node);
                if constexpr (std::is_same_v<T, ast::SwitchStatement>) return bindNode<SwitchStatement>(node);
                if constexpr (std::is_same_v<T, ast::YieldStatement>) return bindNode<YieldStatement>(node);
                if constexpr (std::is_same_v<T, ast::InstanceInitStatement>) return bindNode<InstanceInitStatement>(node);
                throw std::logic_error("AST statement reached SemanticBinder without lowering: " + std::string(typeid(node).name()));
            });
        }

        uptr<Decl> TreeBinder::bind(const ast::Decl& node)
        {
            if (const auto* syntax = dynamic_cast<const ast::FieldDecl*>(&node))
                return bindNode<FieldDecl>(*syntax);
            if (const auto* syntax = dynamic_cast<const ast::EmptyDecl*>(&node))
                return bindNode<EmptyDecl>(*syntax);
            if (const auto* syntax = dynamic_cast<const ast::TypeAliasDecl*>(&node))
                return bindNode<EmptyDecl>(*syntax);
            if (const auto* syntax = dynamic_cast<const ast::AnnotationDecl*>(&node))
                return bindNode<AnnotationDecl>(*syntax);
            if (const auto* syntax = dynamic_cast<const ast::VariableDecl*>(&node))
                return bindNode<VariableDecl>(*syntax);
            if (const auto* syntax = dynamic_cast<const ast::PackageDecl*>(&node))
                return bindNode<PackageDecl>(*syntax);
            if (const auto* syntax = dynamic_cast<const ast::ModuleDecl*>(&node))
                return bindNode<ModuleDecl>(*syntax);
            if (const auto* syntax = dynamic_cast<const ast::ParameterDecl*>(&node))
                return bindNode<ParameterDecl>(*syntax);
            if (const auto* syntax = dynamic_cast<const ast::MethodDecl*>(&node))
                return bindNode<MethodDecl>(*syntax);
            if (const auto* syntax = dynamic_cast<const ast::ConstructorDecl*>(&node))
                return bindNode<ConstructorDecl>(*syntax);
            if (const auto* syntax = dynamic_cast<const ast::InitializerDecl*>(&node))
                return bindNode<InitializerDecl>(*syntax);
            if (const auto* syntax = dynamic_cast<const ast::ClassDecl*>(&node))
                return bindNode<ClassDecl>(*syntax);
            if (const auto* syntax = dynamic_cast<const ast::InterfaceDecl*>(&node))
                return bindNode<InterfaceDecl>(*syntax);
            if (const auto* syntax = dynamic_cast<const ast::EnumDecl*>(&node))
                return bindNode<EnumDecl>(*syntax);
            if (const auto* syntax = dynamic_cast<const ast::RecordDecl*>(&node))
                return bindNode<RecordDecl>(*syntax);
            throw std::logic_error("AST decl reached SemanticBinder without lowering: " + std::string(typeid(node).name()));
        }

        uptr<Pattern> TreeBinder::bind(const ast::Pattern& node)
        {
            if (const auto* syntax = dynamic_cast<const ast::TypePattern*>(&node))
                return bindNode<TypePattern>(*syntax);
            if (const auto* syntax = dynamic_cast<const ast::RecordPattern*>(&node))
                return bindNode<RecordPattern>(*syntax);
            if (const auto* syntax = dynamic_cast<const ast::UnnamedPattern*>(&node))
                return bindNode<UnnamedPattern>(*syntax);
            throw std::logic_error("AST pattern reached SemanticBinder without lowering: " + std::string(typeid(node).name()));
        }

        void TreeBinder::bindFields(FieldDecl& tree, const ast::FieldDecl& node)
        {
            tree.modifiers = bindAll(node.modifiers);
            tree.declaredType = bindOptional(node.type);
            tree.declarators = bindAll(node.declarators);
        }

        void TreeBinder::bindFields(AnnotationDecl& tree, const ast::AnnotationDecl& node)
        {
            if (!tree.symbol)
                tree.name = node.name;
            tree.modifiers = bindAll(node.modifiers);
            tree.members = bindAll(node.members);
        }

        void TreeBinder::bindFields(AnnotationArg& tree, const ast::AnnotationArg& node)
        {
            tree.value = bindOptional(node.value);
            tree.argumentName = node.name;
        }

        void TreeBinder::bindFields(Annotation& tree, const ast::Annotation& node)
        {
            if (!tree.reference)
                tree.Reference::name = node.name;
            tree.arguments = bindAll(node.arguments);
        }

        void TreeBinder::bindFields(ModifierFlag& tree, const ast::ModifierFlag& node)
        {
            tree.flagType = node.flagType;
            tree.annotation = bindOptional(node.annotation);
        }

        void TreeBinder::bindFields(ArrayDimension& tree, const ast::ArrayDimension& node)
        {
            tree.annotations = bindAll(node.annotations);
        }

        void TreeBinder::bindFields(TypeNode& tree, const ast::TypeNode& node)
        {
            tree.type = semantics.findWrittenTypeId(node).value_or(TypeId::Invalid);
            bindTypePaths(tree, node, {});
        }

        std::size_t TreeBinder::nestingDepth(const Symbol* type) const
        {
            std::size_t depth = 0;
            while (type && std::holds_alternative<semantic::TypeSymbol>(type->data)
                && !jcutils::contains(type->modifiers, FlagType::Static))
            {
                const auto* outer = symbol(type->owner);
                if (!outer || !std::holds_alternative<semantic::TypeSymbol>(outer->data))
                    break;
                const auto& current = std::get<semantic::TypeSymbol>(type->data);
                if (current.canonicalName == current.binaryName)
                    break; // Local and anonymous classes have no nested-type step.
                ++depth;
                type = outer;
            }
            return depth;
        }

        void TreeBinder::bindTypePaths(TypeNode& tree, const ast::TypeNode& node, const TypePath& prefix)
        {
            const auto add = [&](const std::vector<ast::Annotation>& annotations, const TypePath& path)
            {
                for (const auto& annotation : annotations)
                    tree.typeAnnotations.push_back({path, bindOptional(annotation)});
            };
            auto path = prefix;
            add(node.annotations, path);
            for (const auto& dimension : node.dimensions)
            {
                add(dimension.annotations, path);
                path.push_back({TypePathKind::ArrayElement});
            }
            if (node.elementType)
                return bindTypePaths(tree, *node.elementType, path);

            tree.leadingAnnotationPath = path;
            bool first = true;
            for (const auto& part : node.nameParts)
            {
                const auto* resolved = symbol(semantics.findReferenceId(part).value_or(SymbolId::Invalid));
                if (!resolved && &part != &node.nameParts.back())
                    continue; // Package segments have no type path.
                if (!resolved)
                    resolved = symbol(semantics.findReferenceId(node).value_or(SymbolId::Invalid));
                auto segment = path;
                segment.insert(segment.end(), nestingDepth(resolved), {TypePathKind::NestedType});
                if (first)
                {
                    tree.leadingAnnotationPath = segment;
                    first = false;
                }
                add(part.annotations, segment);
                for (std::size_t index = 0; index < part.typeArguments.size(); ++index)
                {
                    const auto& argument = part.typeArguments[index];
                    auto argumentPath = segment;
                    argumentPath.push_back({TypePathKind::TypeArgument, static_cast<uint8_t>(index)});
                    add(argument.annotations, argumentPath);
                    if (argument.type)
                    {
                        if (argument.genericType != ast::GenericType::Exact)
                            argumentPath.push_back({TypePathKind::WildcardBound});
                        const auto leading = tree.leadingAnnotationPath;
                        bindTypePaths(tree, *argument.type, argumentPath);
                        tree.leadingAnnotationPath = leading;
                    }
                }
            }
        }

        void TreeBinder::bindFields(GenericParameter& tree, const ast::GenericParameter& node)
        {
            if (!tree.symbol)
                tree.name = node.name;
            tree.annotations = bindAll(node.annotations);
            tree.bounds = bindAll(node.bounds);
        }

        void TreeBinder::bindFields(VariableDeclarator& tree, const ast::VariableDeclarator& node)
        {
            if (!tree.symbol)
                tree.name = node.name;
            tree.dimensions = bindAll(node.dimensions);
            tree.initializer = bindOptional(node.initializer);
        }

        void TreeBinder::bindFields(VariableDecl& tree, const ast::VariableDecl& node)
        {
            tree.modifiers = bindAll(node.modifiers);
            tree.declaredType = bindOptional(node.type);
            tree.declarators = bindAll(node.declarators);
        }

        void TreeBinder::bindFields(TypePattern& tree, const ast::TypePattern& node)
        {
            if (!tree.symbol)
                tree.name = node.name;
            tree.modifiers = bindAll(node.modifiers);
            tree.declaredType = bindOptional(node.type);
        }

        void TreeBinder::bindFields(RecordPattern& tree, const ast::RecordPattern& node)
        {
            tree.declaredType = bindOptional(node.type);
            tree.components = bindAll(node.components);
        }

        void TreeBinder::bindFields(PackageDecl& tree, const ast::PackageDecl& node)
        {
            if (!tree.symbol)
                tree.name = node.name;
            tree.annotations = bindAll(node.annotations);
        }

        void TreeBinder::bindFields(ModuleDirective& tree, const ast::ModuleDirective& node)
        {
            tree.name = node.name;
            tree.directiveType = node.directiveType;
            tree.targetNames = node.targetNames;
            tree.isStatic = node.isStatic;
            tree.isTransitive = node.isTransitive;
        }

        void TreeBinder::bindFields(ModuleDecl& tree, const ast::ModuleDecl& node)
        {
            if (!tree.symbol)
                tree.name = node.name;
            tree.annotations = bindAll(node.annotations);
            tree.isOpen = node.isOpen;
            tree.directives = bindAll(node.directives);
        }

        void TreeBinder::bindFields(CompilationUnit& tree, const ast::CompilationUnit& node)
        {
            tree.unitType = node.unitType;
            tree.packageDecl = bindOptional(node.packageDecl);
            tree.decls = bindAll(node.decls);
            tree.moduleDecl = bindOptional(node.moduleDecl);
        }

        void TreeBinder::bindFields(ParameterDecl& tree, const ast::ParameterDecl& node)
        {
            if (!tree.symbol)
                tree.name = node.name;
            tree.modifiers = bindAll(node.modifiers);
            tree.declaredType = bindOptional(node.type);
            tree.dimensions = bindAll(node.dimensions);
            tree.varargs = bindOptional(node.varargs);
            tree.defaultValue = bindOptional(node.defaultValue);
        }

        void TreeBinder::bindFields(ReceiverParameter& tree, const ast::ReceiverParameter& node)
        {
            tree.declaredType = bindOptional(node.type);
            tree.qualifier = node.qualifier;
        }

        void TreeBinder::bindFields(MethodDecl& tree, const ast::MethodDecl& node)
        {
            if (!tree.symbol)
                tree.name = node.name;
            tree.writtenReturnType = bindOptional(node.returnType);
            tree.returnDimensions = bindAll(node.returnDimensions);
            tree.defaultValue = bindOptional(node.defaultValue);
            tree.modifiers = bindAll(node.modifiers);
            tree.typeParameters = bindAll(node.typeParameters);
            tree.receiverParam = bindOptional(node.receiverParam);
            tree.parameters = bindAll(node.parameters);
            tree.thrownTypes = bindAll(node.thrownTypes);
            tree.body = bindOptional(node.body);
        }

        void TreeBinder::bindFields(ConstructorDecl& tree, const ast::ConstructorDecl& node)
        {
            if (!tree.symbol)
                tree.name = node.name;
            tree.isCompact = node.isCompact;
            if (tree.symbol)
                tree.resultAnnotationPath.resize(nestingDepth(symbol(tree.symbol->owner)), {TypePathKind::NestedType});
            tree.modifiers = bindAll(node.modifiers);
            tree.typeParameters = bindAll(node.typeParameters);
            tree.receiverParam = bindOptional(node.receiverParam);
            tree.parameters = bindAll(node.parameters);
            tree.thrownTypes = bindAll(node.thrownTypes);
            tree.body = bindOptional(node.body);
        }

        void TreeBinder::bindFields(InitializerDecl& tree, const ast::InitializerDecl& node)
        {
            tree.isStatic = node.isStatic;
            tree.body = bindOptional(node.body);
        }

        void TreeBinder::bindFields(ClassDecl& tree, const ast::ClassDecl& node)
        {
            if (!tree.symbol)
                tree.name = node.name;
            tree.typeParameters = bindAll(node.typeParameters);
            tree.superClass = bindOptional(node.superClass);
            tree.interfaces = bindAll(node.interfaces);
            tree.permittedTypes = bindAll(node.permittedTypes);
            tree.modifiers = bindAll(node.modifiers);
            tree.members = bindAll(node.members);
        }

        void TreeBinder::bindFields(InterfaceDecl& tree, const ast::InterfaceDecl& node)
        {
            if (!tree.symbol)
                tree.name = node.name;
            tree.typeParameters = bindAll(node.typeParameters);
            tree.superInterfaces = bindAll(node.superInterfaces);
            tree.permittedTypes = bindAll(node.permittedTypes);
            tree.modifiers = bindAll(node.modifiers);
            tree.members = bindAll(node.members);
        }

        void TreeBinder::bindFields(EnumDecl& tree, const ast::EnumDecl& node)
        {
            if (!tree.symbol)
                tree.name = node.name;
            tree.interfaces = bindAll(node.interfaces);
            tree.modifiers = bindAll(node.modifiers);
            tree.members = bindAll(node.members);
        }

        void TreeBinder::bindFields(RecordComponent& tree, const ast::RecordComponent& node)
        {
            if (!tree.symbol)
                tree.name = node.name;
            tree.annotations = bindAll(node.annotations);
            tree.declaredType = bindOptional(node.type);
            tree.varargs = bindOptional(node.varargs);
        }

        void TreeBinder::bindFields(RecordDecl& tree, const ast::RecordDecl& node)
        {
            if (!tree.symbol)
                tree.name = node.name;
            tree.typeParameters = bindAll(node.typeParameters);
            tree.components = bindAll(node.components);
            tree.interfaces = bindAll(node.interfaces);
            tree.modifiers = bindAll(node.modifiers);
            tree.members = bindAll(node.members);

            // Component annotations are checked once at the header. The assembler filters
            // each copy by @Target and retention, including TYPE_USE on generated types.
            for (const auto& component : node.components)
            {
                const auto propagate = [&](auto& modifiers)
                {
                    for (const auto& annotation : component.annotations)
                    {
                        auto modifier = makeUniq<ModifierFlag>();
                        modifier->annotation = bindNode<Annotation>(annotation);
                        modifiers.push_back(smove(modifier));
                    }
                };
                for (const auto& member : tree.members)
                {
                    if (auto* ctor = dynamic_cast<ConstructorDecl*>(member.get()))
                    {
                        for (const auto& parameter : ctor->parameters)
                            if (!parameter->range && parameter->symbol && parameter->symbol->name == component.name)
                                propagate(parameter->modifiers);
                    }
                    else if (!member->range)
                    {
                        if (auto* field = dynamic_cast<FieldDecl*>(member.get());
                            field && field->declarators.front()->symbol->name == component.name)
                            propagate(field->modifiers);
                        if (auto* method = dynamic_cast<MethodDecl*>(member.get());
                            method && method->symbol->name == component.name && method->parameters.empty())
                            propagate(method->modifiers);
                    }
                }
            }
        }

        void TreeBinder::bindFields(BlockStatement& tree, const ast::BlockStatement& node)
        {
            blocks.emplace(&node, &tree);
            tree.statements = bindAll(node.statements);
        }

        void TreeBinder::bindFields(DeclStatement& tree, const ast::DeclStatement& node)
        {
            tree.declaration = bindOptional(node.declaration);
        }

        void TreeBinder::bindFields(ExprStatement& tree, const ast::ExprStatement& node)
        {
            tree.expression = bindOptional(node.expression);
        }

        void TreeBinder::bindFields(ConstructorCallStatement& tree, const ast::ConstructorCallStatement& node)
        {
            tree.isSuper = node.isSuper;
            tree.qualifier = bindOptional(node.qualifier);
            tree.typeArguments = bindAll(node.typeArguments);
            tree.arguments = bindAll(node.arguments);
        }

        void TreeBinder::bindFields(ReturnStatement& tree, const ast::ReturnStatement& node)
        {
            tree.value = bindOptional(node.value);
        }

        void TreeBinder::bindFields(IfStatement& tree, const ast::IfStatement& node)
        {
            tree.condition = bindOptional(node.condition);
            tree.thenBranch = bindOptional(node.thenBranch);
            tree.elseBranch = bindOptional(node.elseBranch);
        }

        void TreeBinder::bindFields(WhileStatement& tree, const ast::WhileStatement& node)
        {
            Restore loopBreak(breakTarget, tree.id);
            Restore loopContinue(continueTarget, tree.id);
            tree.condition = bindOptional(node.condition);
            tree.body = bindOptional(node.body);
        }

        void TreeBinder::bindFields(DoWhileStatement& tree, const ast::DoWhileStatement& node)
        {
            Restore loopBreak(breakTarget, tree.id);
            Restore loopContinue(continueTarget, tree.id);
            tree.body = bindOptional(node.body);
            tree.condition = bindOptional(node.condition);
        }

        void TreeBinder::bindFields(ForStatement& tree, const ast::ForStatement& node)
        {
            Restore loopBreak(breakTarget, tree.id);
            Restore loopContinue(continueTarget, tree.id);
            tree.initializerDecl = bindOptional(node.initializerDecl);
            tree.initializerExprs = bindAll(node.initializerExprs);
            tree.condition = bindOptional(node.condition);
            tree.updateExprs = bindAll(node.updateExprs);
            tree.body = bindOptional(node.body);
        }

        void TreeBinder::bindFields(LabeledStatement& tree, const ast::LabeledStatement& node)
        {
            tree.label = node.label;
            tree.statement = bindOptional(node.statement);
            tree.gotoTarget = std::ranges::any_of(semantics.gotoTargets, [&node](const auto& entry)
            {
                return entry.second.target == &node;
            });
            if (const auto frame = semantics.gotoEntryLocals.find(&node); frame != semantics.gotoEntryLocals.end())
                tree.gotoEntryLocals = frame->second;
        }

        void TreeBinder::bindFields(BreakStatement& tree, const ast::BreakStatement& node)
        {
            tree.destination = node.label ? labeledTarget(node, false) : breakTarget;
            tree.label = node.label;
        }

        void TreeBinder::bindFields(ContinueStatement& tree, const ast::ContinueStatement& node)
        {
            tree.destination = node.label ? labeledTarget(node, true) : continueTarget;
            tree.label = node.label;
        }

        void TreeBinder::bindFields(GotoStatement& tree, const ast::GotoStatement& node)
        {
            tree.destination = statementId(semantics.gotoTargets.at(&node).target);
            tree.label = node.label;
        }

        void TreeBinder::bindFields(SynchronizedStatement& tree, const ast::SynchronizedStatement& node)
        {
            tree.monitorExpr = bindOptional(node.monitorExpr);
            tree.body = bindOptional(node.body);
        }

        void TreeBinder::bindFields(CatchClause& tree, const ast::CatchClause& node)
        {
            if (!tree.symbol)
                tree.name = node.name;
            tree.modifiers = bindAll(node.modifiers);
            tree.exceptionTypes = bindAll(node.exceptionTypes);
            tree.body = bindOptional(node.body);
        }

        void TreeBinder::bindFields(TryStatement& tree, const ast::TryStatement& node)
        {
            tree.tryBlock = bindOptional(node.tryBlock);
            tree.catches = bindAll(node.catches);
            tree.finallyBlock = bindOptional(node.finallyBlock);
        }

        void TreeBinder::bindFields(ThrowStatement& tree, const ast::ThrowStatement& node)
        {
            tree.value = bindOptional(node.value);
        }

        void TreeBinder::bindFields(SwitchLabel& tree, const ast::SwitchLabel& node)
        {
            tree.caseExprs = bindAll(node.caseExprs);
            tree.patterns = bindAll(node.patterns);
            tree.hasDefault = node.hasDefault;
            tree.guardExpr = bindOptional(node.guardExpr);
        }

        void TreeBinder::bindFields(SwitchCase& tree, const ast::SwitchCase& node)
        {
            tree.labels = bindAll(node.labels);
            tree.statements = bindAll(node.statements);
            tree.ruleExpr = bindOptional(node.ruleExpr);
            tree.ruleStatement = bindOptional(node.ruleStatement);
        }

        void TreeBinder::bindFields(SwitchStatement& tree, const ast::SwitchStatement& node)
        {
            Restore switchBreak(breakTarget, tree.id);
            tree.selectorExpr = bindOptional(node.selectorExpr);
            tree.cases = bindAll(node.cases);
        }

        void TreeBinder::bindFields(YieldStatement& tree, const ast::YieldStatement& node)
        {
            tree.switchTarget = yieldTarget;
            tree.value = bindOptional(node.value);
        }

        void TreeBinder::bindFields(ArithmeticExpr& tree, const ast::ArithmeticExpr& node)
        {
            tree.op = node.op;
            tree.left = bindOptional(node.left);
            tree.right = bindOptional(node.right);
        }

        void TreeBinder::bindFields(AssignExpr& tree, const ast::AssignExpr& node)
        {
            tree.op = node.op;
            tree.left = bindOptional(node.left);
            tree.right = bindOptional(node.right);
        }

        void TreeBinder::bindFields(UpdateExpr& tree, const ast::UpdateExpr& node)
        {
            Restore update(updateTarget, tree.id);
            tree.target = bindOptional(node.target);
            tree.value = bindOptional(node.value);
            tree.returnOldValue = node.returnOldValue;
        }

        void TreeBinder::bindFields(CompareExpr& tree, const ast::CompareExpr& node)
        {
            tree.op = node.op;
            tree.left = bindOptional(node.left);
            tree.right = bindOptional(node.right);
        }

        void TreeBinder::bindFields(LogicalExpr& tree, const ast::LogicalExpr& node)
        {
            tree.op = node.op;
            tree.left = bindOptional(node.left);
            tree.right = bindOptional(node.right);
        }

        void TreeBinder::bindFields(BitwiseExpr& tree, const ast::BitwiseExpr& node)
        {
            tree.op = node.op;
            tree.left = bindOptional(node.left);
            tree.right = bindOptional(node.right);
        }

        void TreeBinder::bindFields(ShiftExpr& tree, const ast::ShiftExpr& node)
        {
            tree.op = node.op;
            tree.left = bindOptional(node.left);
            tree.right = bindOptional(node.right);
        }

        void TreeBinder::bindFields(UnaryExpr& tree, const ast::UnaryExpr& node)
        {
            tree.op = node.op;
            tree.operand = bindOptional(node.operand);
        }

        void TreeBinder::bindFields(ConditionalExpr& tree, const ast::ConditionalExpr& node)
        {
            tree.condition = bindOptional(node.condition);
            tree.whenTrue = bindOptional(node.whenTrue);
            tree.whenFalse = bindOptional(node.whenFalse);
        }

        void TreeBinder::bindFields(NameExpr& tree, const ast::NameExpr& node)
        {
            if (!tree.reference)
                tree.Reference::name = node.name;
        }

        void TreeBinder::bindFields(ParenExpr& tree, const ast::ParenExpr& node)
        {
            tree.expression = bindOptional(node.expression);
        }

        void TreeBinder::bindFields(ThisExpr& tree, const ast::ThisExpr& node)
        {
            tree.qualifier = node.qualifier;
        }

        void TreeBinder::bindFields(SuperExpr& tree, const ast::SuperExpr& node)
        {
            tree.qualifier = node.qualifier;
        }

        void TreeBinder::bindFields(MemberAccessExpr& tree, const ast::MemberAccessExpr& node)
        {
            if (!tree.reference)
                tree.Reference::name = node.name;
            tree.receiver = bindOptional(node.receiver);
        }

        void TreeBinder::bindFields(ArrayAccessExpr& tree, const ast::ArrayAccessExpr& node)
        {
            tree.arrayExpr = bindOptional(node.arrayExpr);
            tree.indexExpr = bindOptional(node.indexExpr);
        }

        void TreeBinder::bindFields(CallExpr& tree, const ast::CallExpr& node)
        {
            tree.callee = bindOptional(node.callee);
            tree.typeArguments = bindAll(node.typeArguments);
            tree.arguments = bindAll(node.arguments);
        }

        void TreeBinder::bindFields(NewExpr& tree, const ast::NewExpr& node)
        {
            tree.argumentParameterOrder = node.argumentParameterOrder;
            tree.argumentDesignators = node.argumentDesignators;
            tree.qualifier = bindOptional(node.qualifier);
            tree.classType = bindOptional(node.type);
            tree.typeArguments = bindAll(node.typeArguments);
            tree.arguments = bindAll(node.arguments);
            if (node.anonymousBaseType && tree.classType && tree.classType->reference)
            {
                const auto* enclosing = symbol(tree.classType->reference->owner);
                TypeNode base;
                const TypePath prefix(nestingDepth(enclosing) + 1, {TypePathKind::NestedType});
                bindTypePaths(base, *node.anonymousBaseType, prefix);
                tree.anonymousTypeAnnotations = smove(base.typeAnnotations);
            }
            if (node.loweredReference)
            {
                const auto& reference = *node.loweredReference;
                tree.loweredReference.emplace(NewExpr::ReferenceTypeAnnotations{
                    .constructor = !reference.methodName, .qualifier = bindOptional(reference.typeQualifier),
                    .arguments = bindAll(reference.typeArguments)
                });
            }
        }

        void TreeBinder::bindFields(ArrayInitializerExpr& tree, const ast::ArrayInitializerExpr& node)
        {
            if (const auto* info = semantics.findExpression(node); info && info->collectionInitializer)
            {
                const auto& initializer = *info->collectionInitializer;
                tree.collectionConstructor = symbol(initializer.constructor);
                tree.collectionInsertion = symbol(initializer.insertion);
                tree.collectionInitialCapacity = initializer.initialCapacity;
                if (tree.collectionInsertion && initializer.elementTypes.size() == 2)
                {
                    for (const auto& element : node.elements)
                        for (const auto& part : static_cast<const ast::ArrayInitializerExpr&>(*element).elements)
                            tree.elements.push_back(bind(*part));
                    return;
                }
            }
            tree.elements = bindAll(node.elements);
        }

        void TreeBinder::bindFields(ArrayDimensionExpr& tree, const ast::ArrayDimensionExpr& node)
        {
            tree.annotations = bindAll(node.annotations);
            tree.sizeExpr = bindOptional(node.sizeExpr);
        }

        void TreeBinder::bindFields(NewArrayExpr& tree, const ast::NewArrayExpr& node)
        {
            tree.elementType = bindOptional(node.elementType);
            tree.dimensions = bindAll(node.dimensions);
            tree.initializer = bindOptional(node.initializer);
        }

        void TreeBinder::bindFields(ClassLiteralExpr& tree, const ast::ClassLiteralExpr& node)
        {
            tree.literalType = bindOptional(node.type);
        }

        void TreeBinder::bindFields(CastExpr& tree, const ast::CastExpr& node)
        {
            tree.castType = bindOptional(node.castType);
            tree.additionalBounds = bindAll(node.additionalBounds);
            tree.value = bindOptional(node.value);
        }

        void TreeBinder::bindFields(InstanceOfExpr& tree, const ast::InstanceOfExpr& node)
        {
            tree.value = bindOptional(node.value);
            tree.testType = bindOptional(node.testType);
            tree.pattern = bindOptional(node.pattern);
        }

        void TreeBinder::bindFields(SwitchExpr& tree, const ast::SwitchExpr& node)
        {
            Restore switchYield(yieldTarget, tree.id);
            tree.selectorExpr = bindOptional(node.selectorExpr);
            tree.cases = bindAll(node.cases);
        }

        void TreeBinder::bindFields(IntExpr& tree, const ast::IntExpr& node)
        {
            tree.value = node.value;
        }

        void TreeBinder::bindFields(LongExpr& tree, const ast::LongExpr& node)
        {
            tree.value = node.value;
        }

        void TreeBinder::bindFields(FloatExpr& tree, const ast::FloatExpr& node)
        {
            tree.value = node.value;
        }

        void TreeBinder::bindFields(DoubleExpr& tree, const ast::DoubleExpr& node)
        {
            tree.value = node.value;
        }

        void TreeBinder::bindFields(CharExpr& tree, const ast::CharExpr& node)
        {
            tree.value = node.value;
        }

        void TreeBinder::bindFields(ShortExpr& tree, const ast::ShortExpr& node)
        {
            tree.value = node.value;
        }

        void TreeBinder::bindFields(ByteExpr& tree, const ast::ByteExpr& node)
        {
            tree.value = node.value;
        }

        void TreeBinder::bindFields(BooleanExpr& tree, const ast::BooleanExpr& node)
        {
            tree.value = node.value;
        }

        void TreeBinder::bindFields(StringExpr& tree, const ast::StringExpr& node)
        {
            tree.value = node.value;
        }

        void TreeBinder::bindFields(ConversionExpr& tree, const ast::ConversionExpr& node)
        {
            tree.conversion = node.kind;
            tree.value = bindOptional(node.value);
        }

        void TreeBinder::bindFields(InstanceInitStatement& tree, const ast::InstanceInitStatement& node)
        {
            if (node.body)
                sharedInitializers.emplace_back(&tree, node.body);
        }

        void TreeBinder::bindFields(UpdateValueExpr& tree, const ast::UpdateValueExpr& node)
        {
            tree.updateTarget = updateTarget;
        }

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

    symbolic::SymbolicAST SemanticBinder::bind(LoweringResult&& lowered)
    {
        const auto& semantics = lowered.semanticResult;
        symbolic::SymbolicAST result{.targetLevel = lowered.targetLevel};
        result.symbols.reserve(semantics.symbols.size());
        result.scopes.reserve(semantics.scopes.size());
        for (const auto& [id, record] : semantics.symbols)
        {
            symbolic::Symbol symbol{.id = id, .name = record.name, .qualifiedName = qualifiedName(semantics, id),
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
        units.reserve(semantics.sourceUnits.size());
        for (const auto& [id, unit] : semantics.sourceUnits)
            units.emplace(unit.tree, &unit);

        TreeBinder binder(semantics, result);
        for (const auto& [file, parsed] : lowered.parserResults)
            result.units.emplace(file, binder.bindUnit(parsed.compilationUnit, *units.at(&parsed.compilationUnit)));
        binder.linkInitializers();
        result.types = smove(lowered.semanticResult.types);
        return result;
    }
}
