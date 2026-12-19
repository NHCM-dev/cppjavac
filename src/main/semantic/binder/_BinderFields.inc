    void TreeBinder::fields(Node& tree, const ast::FieldDecl& node)
    {
        add(tree, "Modifiers", node.modifiers);
        add(tree, "Type", node.type);
        add(tree, "Declarators", node.declarators);
    }

    void TreeBinder::fields(Node& tree, const ast::AnnotationDecl& node)
    {
        name(tree, node.name);
        add(tree, "Modifiers", node.modifiers);
        add(tree, "Members", node.members);
    }

    void TreeBinder::fields(Node& tree, const ast::AnnotationArg& node)
    {
        if (node.name)
            name(tree, *node.name);
        add(tree, "Value", node.value);
    }

    void TreeBinder::fields(Node& tree, const ast::Annotation& node)
    {
        name(tree, node.name);
        add(tree, "Arguments", node.arguments);
    }

    void TreeBinder::fields(Node& tree, const ast::ModifierFlag& node)
    {
        add(tree, "Keyword", node.flagType);
        add(tree, "Annotation", node.annotation);
    }

    void TreeBinder::fields(Node& tree, const ast::ArrayDimension& node)
    {
        add(tree, "Annotations", node.annotations);
    }

    void TreeBinder::fields(Node& tree, const ast::TypeNode& node)
    {
        add(tree, "Annotations", node.annotations);
        for (const auto& part : node.nameParts)
        {
            add(tree, "Annotations", part.annotations);
            for (const auto& argument : part.typeArguments)
                add(tree, "Type argument annotations", argument.annotations);
        }
        for (const auto& dimension : node.dimensions)
            add(tree, "Dimension annotations", dimension.annotations);
    }

    void TreeBinder::fields(Node& tree, const ast::GenericParameter& node)
    {
        name(tree, node.name);
        add(tree, "Annotations", node.annotations);
        add(tree, "Bounds", node.bounds);
    }

    void TreeBinder::fields(Node& tree, const ast::VariableDeclarator& node)
    {
        name(tree, node.name);
        add(tree, "Dimensions", node.dimensions);
        add(tree, "Initializer", node.initializer);
    }

    void TreeBinder::fields(Node& tree, const ast::VariableDecl& node)
    {
        add(tree, "Modifiers", node.modifiers);
        add(tree, "Type", node.type);
        add(tree, "Declarators", node.declarators);
    }

    void TreeBinder::fields(Node& tree, const ast::TypePattern& node)
    {
        name(tree, node.name);
        add(tree, "Modifiers", node.modifiers);
        add(tree, "Type", node.type);
    }

    void TreeBinder::fields(Node& tree, const ast::RecordPattern& node)
    {
        add(tree, "Type", node.type);
        add(tree, "Components", node.components);
    }

    void TreeBinder::fields(Node& tree, const ast::PackageDecl& node)
    {
        name(tree, node.name);
        add(tree, "Annotations", node.annotations);
    }

    void TreeBinder::fields(Node& tree, const ast::ModuleDirective& node)
    {
        name(tree, node.name);
        add(tree, "Kind", node.directiveType);
        add(tree, "Target names", node.targetNames);
        add(tree, "Static", node.isStatic);
        add(tree, "Transitive", node.isTransitive);
    }

    void TreeBinder::fields(Node& tree, const ast::ModuleDecl& node)
    {
        name(tree, node.name);
        add(tree, "Annotations", node.annotations);
        add(tree, "Open", node.isOpen);
        add(tree, "Directives", node.directives);
    }

    void TreeBinder::fields(Node& tree, const ast::CompilationUnit& node)
    {
        add(tree, "Kind", node.unitType);
        add(tree, "Package", node.packageDecl);
        add(tree, "Declarations", node.decls);
        add(tree, "Module", node.moduleDecl);
    }

    void TreeBinder::fields(Node& tree, const ast::ParameterDecl& node)
    {
        name(tree, node.name);
        add(tree, "Modifiers", node.modifiers);
        add(tree, "Type", node.type);
        add(tree, "Dimensions", node.dimensions);
        add(tree, "Varargs", node.varargs);
        add(tree, "Default value", node.defaultValue);
    }

    void TreeBinder::fields(Node& tree, const ast::ReceiverParameter& node)
    {
        add(tree, "Type", node.type);
    }

    void TreeBinder::fields(Node& tree, const ast::MethodDecl& node)
    {
        name(tree, node.name);
        add(tree, "Modifiers", node.modifiers);
        add(tree, "Type parameters", node.typeParameters);
        add(tree, "Returns", node.returnType);
        add(tree, "Receiver", node.receiverParam);
        add(tree, "Parameters", node.parameters);
        add(tree, "Return dimensions", node.returnDimensions);
        add(tree, "Throws", node.thrownTypes);
        add(tree, "Default value", node.defaultValue);
        add(tree, "Body", node.body);
    }

    void TreeBinder::fields(Node& tree, const ast::ConstructorDecl& node)
    {
        name(tree, node.name);
        add(tree, "Modifiers", node.modifiers);
        add(tree, "Compact", node.isCompact);
        add(tree, "Type parameters", node.typeParameters);
        add(tree, "Receiver", node.receiverParam);
        add(tree, "Parameters", node.parameters);
        add(tree, "Throws", node.thrownTypes);
        add(tree, "Body", node.body);
    }

    void TreeBinder::fields(Node& tree, const ast::InitializerDecl& node)
    {
        add(tree, "Static", node.isStatic);
        add(tree, "Body", node.body);
    }

    void TreeBinder::fields(Node& tree, const ast::ClassDecl& node)
    {
        name(tree, node.name);
        add(tree, "Modifiers", node.modifiers);
        add(tree, "Type parameters", node.typeParameters);
        add(tree, "Extends", node.superClass);
        add(tree, "Implements", node.interfaces);
        add(tree, "Permits", node.permittedTypes);
        add(tree, "Members", node.members);
    }

    void TreeBinder::fields(Node& tree, const ast::InterfaceDecl& node)
    {
        name(tree, node.name);
        add(tree, "Modifiers", node.modifiers);
        add(tree, "Type parameters", node.typeParameters);
        add(tree, "Extends", node.superInterfaces);
        add(tree, "Permits", node.permittedTypes);
        add(tree, "Members", node.members);
    }

    void TreeBinder::fields(Node& tree, const ast::EnumDecl& node)
    {
        name(tree, node.name);
        add(tree, "Modifiers", node.modifiers);
        add(tree, "Implements", node.interfaces);
        add(tree, "Members", node.members);
    }

    void TreeBinder::fields(Node& tree, const ast::RecordComponent& node)
    {
        name(tree, node.name);
        add(tree, "Annotations", node.annotations);
        add(tree, "Type", node.type);
        add(tree, "Varargs", node.varargs);
    }

    void TreeBinder::fields(Node& tree, const ast::RecordDecl& node)
    {
        name(tree, node.name);
        add(tree, "Modifiers", node.modifiers);
        add(tree, "Type parameters", node.typeParameters);
        add(tree, "Components", node.components);
        add(tree, "Implements", node.interfaces);
        add(tree, "Members", node.members);
    }

    void TreeBinder::fields(Node& tree, const ast::BlockStatement& node)
    {
        add(tree, "Statements", node.statements);
    }

    void TreeBinder::fields(Node& tree, const ast::DeclStatement& node)
    {
        add(tree, "Declaration", node.declaration);
    }

    void TreeBinder::fields(Node& tree, const ast::ExprStatement& node)
    {
        add(tree, "Expression", node.expression);
    }

    void TreeBinder::fields(Node& tree, const ast::ConstructorCallStatement& node)
    {
        add(tree, "Super", node.isSuper);
        add(tree, "Qualifier", node.qualifier);
        add(tree, "Arguments", node.arguments);
    }

    void TreeBinder::fields(Node& tree, const ast::ReturnStatement& node)
    {
        add(tree, "Value", node.value);
    }

    void TreeBinder::fields(Node& tree, const ast::IfStatement& node)
    {
        add(tree, "Condition", node.condition);
        add(tree, "Then branch", node.thenBranch);
        add(tree, "Else branch", node.elseBranch);
    }

    void TreeBinder::fields(Node& tree, const ast::WhileStatement& node)
    {
        add(tree, "Condition", node.condition);
        add(tree, "Body", node.body);
    }

    void TreeBinder::fields(Node& tree, const ast::DoWhileStatement& node)
    {
        add(tree, "Body", node.body);
        add(tree, "Condition", node.condition);
    }

    void TreeBinder::fields(Node& tree, const ast::ForStatement& node)
    {
        add(tree, "Initializer declaration", node.initializerDecl);
        add(tree, "Initializers", node.initializerExprs);
        add(tree, "Condition", node.condition);
        add(tree, "Updates", node.updateExprs);
        add(tree, "Body", node.body);
    }

    void TreeBinder::fields(Node& tree, const ast::LabeledStatement& node)
    {
        add(tree, "Label", node.label);
        add(tree, "Statement", node.statement);
    }

    void TreeBinder::fields(Node& tree, const ast::BreakStatement& node)
    {
        add(tree, "Label", node.label);
    }

    void TreeBinder::fields(Node& tree, const ast::ContinueStatement& node)
    {
        add(tree, "Label", node.label);
    }

    void TreeBinder::fields(Node& tree, const ast::GotoStatement& node)
    {
        add(tree, "Label", node.label);
    }

    void TreeBinder::fields(Node& tree, const ast::SynchronizedStatement& node)
    {
        add(tree, "Monitor", node.monitorExpr);
        add(tree, "Body", node.body);
    }

    void TreeBinder::fields(Node& tree, const ast::CatchClause& node)
    {
        name(tree, node.name);
        add(tree, "Modifiers", node.modifiers);
        add(tree, "Exception types", node.exceptionTypes);
        add(tree, "Body", node.body);
    }

    void TreeBinder::fields(Node& tree, const ast::TryStatement& node)
    {
        add(tree, "Try body", node.tryBlock);
        add(tree, "Catches", node.catches);
        add(tree, "Finally", node.finallyBlock);
    }

    void TreeBinder::fields(Node& tree, const ast::ThrowStatement& node)
    {
        add(tree, "Value", node.value);
    }

    void TreeBinder::fields(Node& tree, const ast::SwitchLabel& node)
    {
        add(tree, "Values", node.caseExprs);
        add(tree, "Patterns", node.patterns);
        add(tree, "Default", node.hasDefault);
        add(tree, "Guard", node.guardExpr);
    }

    void TreeBinder::fields(Node& tree, const ast::SwitchCase& node)
    {
        add(tree, "Labels", node.labels);
        add(tree, "Statements", node.statements);
        add(tree, "Rule expr", node.ruleExpr);
        add(tree, "Rule statement", node.ruleStatement);
    }

    void TreeBinder::fields(Node& tree, const ast::SwitchStatement& node)
    {
        add(tree, "Selector", node.selectorExpr);
        add(tree, "Cases", node.cases);
    }

    void TreeBinder::fields(Node& tree, const ast::YieldStatement& node)
    {
        add(tree, "Value", node.value);
    }

    void TreeBinder::fields(Node& tree, const ast::ArithmeticExpr& node)
    {
        add(tree, "Operator", node.op);
        add(tree, "Left", node.left);
        add(tree, "Right", node.right);
    }

    void TreeBinder::fields(Node& tree, const ast::AssignExpr& node)
    {
        add(tree, "Operator", node.op);
        add(tree, "Left", node.left);
        add(tree, "Right", node.right);
    }

    void TreeBinder::fields(Node& tree, const ast::UpdateExpr& node)
    {
        add(tree, "Target", node.target);
        add(tree, "Value", node.value);
        add(tree, "Returns original value", node.returnOldValue);
    }

    void TreeBinder::fields(Node& tree, const ast::CompareExpr& node)
    {
        add(tree, "Operator", node.op);
        add(tree, "Left", node.left);
        add(tree, "Right", node.right);
    }

    void TreeBinder::fields(Node& tree, const ast::LogicalExpr& node)
    {
        add(tree, "Operator", node.op);
        add(tree, "Left", node.left);
        add(tree, "Right", node.right);
    }

    void TreeBinder::fields(Node& tree, const ast::BitwiseExpr& node)
    {
        add(tree, "Operator", node.op);
        add(tree, "Left", node.left);
        add(tree, "Right", node.right);
    }

    void TreeBinder::fields(Node& tree, const ast::ShiftExpr& node)
    {
        add(tree, "Operator", node.op);
        add(tree, "Left", node.left);
        add(tree, "Right", node.right);
    }

    void TreeBinder::fields(Node& tree, const ast::UnaryExpr& node)
    {
        add(tree, "Operator", node.op);
        add(tree, "Operand", node.operand);
    }

    void TreeBinder::fields(Node& tree, const ast::ConditionalExpr& node)
    {
        add(tree, "Condition", node.condition);
        add(tree, "When true", node.whenTrue);
        add(tree, "When false", node.whenFalse);
    }

    void TreeBinder::fields(Node& tree, const ast::NameExpr& node)
    {
        name(tree, node.name);
    }

    void TreeBinder::fields(Node& tree, const ast::ParenExpr& node)
    {
        add(tree, "Expression", node.expression);
    }

    void TreeBinder::fields(Node& tree, const ast::MemberAccessExpr& node)
    {
        name(tree, node.name);
        add(tree, "Receiver", node.receiver);
    }

    void TreeBinder::fields(Node& tree, const ast::ArrayAccessExpr& node)
    {
        add(tree, "Array expr", node.arrayExpr);
        add(tree, "Index expr", node.indexExpr);
    }

    void TreeBinder::fields(Node& tree, const ast::CallExpr& node)
    {
        add(tree, "Callee", node.callee);
        add(tree, "Arguments", node.arguments);
    }

    void TreeBinder::fields(Node& tree, const ast::NewExpr& node)
    {
        add(tree, "Qualifier", node.qualifier);
        add(tree, "Type", node.type);
        add(tree, "Arguments", node.arguments);
    }

    void TreeBinder::fields(Node& tree, const ast::ArrayInitializerExpr& node)
    {
        add(tree, "Elements", node.elements);
    }

    void TreeBinder::fields(Node& tree, const ast::ArrayDimensionExpr& node)
    {
        add(tree, "Annotations", node.annotations);
        add(tree, "Size", node.sizeExpr);
    }

    void TreeBinder::fields(Node& tree, const ast::NewArrayExpr& node)
    {
        add(tree, "Element type", node.elementType);
        add(tree, "Dimensions", node.dimensions);
        add(tree, "Initializer", node.initializer);
    }

    void TreeBinder::fields(Node& tree, const ast::ClassLiteralExpr& node)
    {
        add(tree, "Type", node.type);
    }

    void TreeBinder::fields(Node& tree, const ast::CastExpr& node)
    {
        add(tree, "Cast type", node.castType);
        add(tree, "Additional bounds", node.additionalBounds);
        add(tree, "Value", node.value);
    }

    void TreeBinder::fields(Node& tree, const ast::InstanceOfExpr& node)
    {
        add(tree, "Value", node.value);
        add(tree, "Test type", node.testType);
        add(tree, "Pattern", node.pattern);
    }

    void TreeBinder::fields(Node& tree, const ast::SwitchExpr& node)
    {
        add(tree, "Selector", node.selectorExpr);
        add(tree, "Cases", node.cases);
    }

    void TreeBinder::fields(Node& tree, const ast::IntExpr& node)
    {
        add(tree, "Value", node.value);
    }

    void TreeBinder::fields(Node& tree, const ast::LongExpr& node)
    {
        add(tree, "Value", node.value);
    }

    void TreeBinder::fields(Node& tree, const ast::FloatExpr& node)
    {
        add(tree, "Value", node.value);
    }

    void TreeBinder::fields(Node& tree, const ast::DoubleExpr& node)
    {
        add(tree, "Value", node.value);
    }

    void TreeBinder::fields(Node& tree, const ast::CharExpr& node)
    {
        add(tree, "Value", node.value);
    }

    void TreeBinder::fields(Node& tree, const ast::ShortExpr& node)
    {
        add(tree, "Value", node.value);
    }

    void TreeBinder::fields(Node& tree, const ast::ByteExpr& node)
    {
        add(tree, "Value", node.value);
    }

    void TreeBinder::fields(Node& tree, const ast::BooleanExpr& node)
    {
        add(tree, "Value", node.value);
    }

    void TreeBinder::fields(Node& tree, const ast::StringExpr& node)
    {
        add(tree, "Value", node.value);
    }

    void TreeBinder::fields(Node& tree, const ast::ConversionExpr& node)
    {
        add(tree, "Conversion", node.kind);
        add(tree, "Value", node.value);
    }

    void TreeBinder::fields(Node& tree, const ast::SuperExpr& node)
    {
        if (!node.qualifier.empty())
            add(tree, "Qualifier", node.qualifier);
    }
