#include "SemanticAnalyzer.h"

#include <algorithm>
#include <stdexcept>

#include "main/bytecode/defs/AttributeDef.h"

namespace javac::semantic
{
    namespace
    {
        using analyzer_detail::AnnotationMetadata;
        using analyzer_detail::Remaining;

        AnnotationRetention sourceRetention(const ast::Annotation& annotation)
        {
            if (annotation.arguments.empty())
                return AnnotationRetention::Class;
            const auto* value = annotation.arguments.front().value.get();
            ustr_view name;
            if (const auto* member = dynamic_cast<const ast::MemberAccessExpr*>(value))
                name = member->name;
            else if (const auto* constant = dynamic_cast<const ast::NameExpr*>(value))
                name = constant->name;
            if (name == u"RUNTIME")
                return AnnotationRetention::Runtime;
            if (name == u"SOURCE")
                return AnnotationRetention::Source;
            return AnnotationRetention::Class;
        }

        void skipElementValue(HexReader& input)
        {
            std::vector<Remaining> stack{{1}};
            while (!stack.empty())
            {
                auto& next = stack.back();
                if (next.count == 0)
                {
                    stack.pop_back();
                    continue;
                }
                --next.count;
                if (next.named)
                    input.skip(2);
                switch (input.readU1())
                {
                    case 'e':
                        input.skip(4);
                        break;
                    case '@':
                        input.skip(2);
                        stack.push_back({input.readU2(), true});
                        break;
                    case '[':
                        stack.push_back({input.readU2()});
                        break;
                    default:
                        input.skip(2);
                        break;
                }
            }
        }

        AnnotationMetadata readAnnotationMetadata(const bc::ClassFile& file)
        {
            AnnotationMetadata metadata;
            for (const auto attributeName : {bc::RUNTIME_VISIBLE_ANNOTATIONS_ATTRIBUTE_NAME,
                                             bc::RUNTIME_INVISIBLE_ANNOTATIONS_ATTRIBUTE_NAME})
            {
                const auto* attribute = file.findAttribute(attributeName);
                if (!attribute)
                    continue;
                HexReader input(attribute->bytes());
                const auto count = input.readU2();
                for (unsigned i = 0; i < count; ++i)
                {
                    const auto annotation = file.utf8At(input.readU2());
                    const auto pairs = input.readU2();
                    metadata.repeatable |= annotation == u"Ljava/lang/annotation/Repeatable;";
                    for (unsigned pair = 0; pair < pairs; ++pair)
                    {
                        const auto name = file.utf8At(input.readU2());
                        if (annotation == u"Ljava/lang/annotation/Retention;" && name == u"value")
                        {
                            if (input.readU1() != 'e' || file.utf8At(input.readU2()) != u"Ljava/lang/annotation/RetentionPolicy;")
                                throw std::runtime_error("Invalid @Retention in class file");
                            const auto policy = file.utf8At(input.readU2());
                            if (policy == u"RUNTIME")
                                metadata.retention = AnnotationRetention::Runtime;
                            else if (policy == u"SOURCE")
                                metadata.retention = AnnotationRetention::Source;
                            continue;
                        }
                        if (annotation == u"Ljava/lang/annotation/Repeatable;" && name == u"value")
                        {
                            if (input.readU1() != 'c')
                                throw std::runtime_error("Invalid @Repeatable in class file");
                            if (const auto container = file.utf8At(input.readU2()))
                                metadata.containerDescriptor = *container;
                            continue;
                        }
                        if (annotation != u"Ljava/lang/annotation/Target;" || name != u"value")
                        {
                            skipElementValue(input);
                            continue;
                        }
                        auto& targets = metadata.targets.emplace();
                        if (input.readU1() != '[')
                            throw std::runtime_error("Invalid @Target in class file");
                        const auto values = input.readU2();
                        for (unsigned j = 0; j < values; ++j)
                        {
                            if (input.readU1() != 'e' || file.utf8At(input.readU2()) != u"Ljava/lang/annotation/ElementType;")
                                throw std::runtime_error("Invalid @Target element in class file");
                            if (const auto target = file.utf8At(input.readU2()))
                                targets.emplace_back(*target);
                        }
                    }
                }
            }
            return metadata;
        }
    }

    void SemanticAnalyzer::readApiFlags(SymbolId id, const bc::ClassFile& file,
        std::span<const bc::AttributeInfo> attributes)
    {
        ApiFlags flags;
        flags.deprecated = file.findAttribute<bc::DeprecatedAttr>(attributes) != nullptr;
        flags.preview = file.getMinorVersion() == 65535;
        flags.malformed = file.getMajorVersion() >= 56 && file.getMinorVersion() != 0 && !flags.preview;
        try
        {
            for (const auto name : {bc::RUNTIME_VISIBLE_ANNOTATIONS_ATTRIBUTE_NAME,
                                    bc::RUNTIME_INVISIBLE_ANNOTATIONS_ATTRIBUTE_NAME})
            {
                const auto* attribute = file.findAttribute(attributes, name);
                if (!attribute) continue;
                HexReader input(attribute->bytes());
                const auto count = input.readU2();
                for (unsigned i = 0; i < count; ++i)
                {
                    const auto annotation = file.utf8At(input.readU2());
                    const auto pairs = input.readU2();
                    const bool deprecated = annotation == u"Ljava/lang/Deprecated;";
                    flags.deprecated |= deprecated;
                    flags.restricted |= annotation == u"Ljdk/internal/javac/Restricted;";
                    flags.preview |= annotation == u"Ljdk/internal/javac/PreviewFeature;";
                    flags.valueBased |= annotation == u"Ljdk/internal/ValueBased;";
                    for (unsigned pair = 0; pair < pairs; ++pair)
                    {
                        const auto key = file.utf8At(input.readU2());
                        if (deprecated && key == u"forRemoval")
                        {
                            if (input.readU1() != 'Z')
                                throw std::invalid_argument("Invalid @Deprecated.forRemoval");
                            const auto* value = file.constantAt<bc::IntegerConstantPoolObj>(input.readU2());
                            if (!value) throw std::invalid_argument("Invalid annotation constant");
                            flags.removal = value->value != 0;
                        }
                        else skipElementValue(input);
                    }
                }
            }
        }
        catch (const std::exception&)
        {
            flags.malformed = true;
        }
        if (flags.deprecated || flags.restricted || flags.preview || flags.malformed || flags.valueBased)
            apiMetadata.emplace(id, flags);
    }

    SymbolId SemanticAnalyzer::resolveAnnotationType(const ast::Annotation& annotation, SourceUnitId unit,
                                                    ScopeId scope, bool diagnose)
    {
        ast::TypeNode name;
        name.range = annotation.range;
        ustr_view remaining = annotation.name;
        while (!remaining.empty())
        {
            const auto dot = remaining.find(u'.');
            auto& part = name.nameParts.emplace_back();
            part.name = remaining.substr(0, dot);
            part.range = annotation.range;
            if (dot == ustr_view::npos)
                break;
            remaining.remove_prefix(dot + 1);
        }
        const TypeId type = resolveType(name, unit, scope, diagnose);
        result.references.erase(&name);
        result.writtenTypes.erase(&name);
        if (type == TypeId::Invalid)
            return SymbolId::Invalid;
        const auto* declared = std::get_if<DeclaredType>(&queryType(type));
        if (declared && queryAsTypeSymbol(declared->declaration).kind == TypeDeclarationKind::Annotation)
            return declared->declaration;
        if (diagnose)
        {
            const auto* variable = std::get_if<TypeVariable>(&queryType(type));
            const auto symbol = declared ? declared->declaration : variable ? variable->declaration : SymbolId::Invalid;
            noticeError(SemanticErrorKind::InvalidAnnotationType, unit, annotation.range, {symbol});
        }
        return SymbolId::Invalid;
    }

    SymbolId SemanticAnalyzer::analyzeAnnotation(const ast::Annotation& annotation, SourceUnitId unit, ScopeId scope)
    {
        const SymbolId id = resolveAnnotationType(annotation, unit, scope, true);
        if (id == SymbolId::Invalid)
            return id;

        result.references.emplace(&annotation, id);
        result.expressions[&annotation].type = addType(DeclaredType{.declaration = id});
        loadExternalMembers(id);
        const auto& methods = queryScope(queryAsTypeSymbol(id).memberScope).methods;
        std::unordered_set<ustr> supplied;
        for (const auto& argument : annotation.arguments)
        {
            const ustr name = argument.name.value_or(u"value");
            if (!supplied.insert(name).second)
            {
                noticeError(SemanticErrorKind::DuplicateAnnotationElement, unit, argument.range,
                            {}, {}, std::nullopt, name);
                continue;
            }
            const auto element = methods.find(name);
            if (element == methods.end())
            {
                noticeError(SemanticErrorKind::UnknownAnnotationElement, unit, argument.range,
                            {id}, {}, std::nullopt, name);
                continue;
            }
            const SymbolId method = element->second.front().symbol;
            result.references.emplace(&argument, method);
            checkAnnotationValue(*argument.value, queryAsExecutableSymbol(method).returnType, unit, scope);
            if (queryAsTypeSymbol(id).canonicalName == u"java.lang.annotation.Target" && name == u"value")
            {
                if (const auto* array = dynamic_cast<const ast::ArrayInitializerExpr*>(argument.value.get()))
                {
                    std::unordered_set<SymbolId> targets;
                    for (const auto& value : array->elements)
                    {
                        const auto target = result.references.find(value.get());
                        if (target != result.references.end() && !targets.insert(target->second).second)
                            noticeError(SemanticErrorKind::DuplicateAnnotationTarget, unit, value->range, {target->second});
                    }
                }
            }
        }
        for (const auto& [name, entries] : methods)
        {
            const auto& element = queryAsExecutableSymbol(entries.front().symbol);
            if (element.kind == ExecutableKind::AnnotationElement && !element.hasAnnotationDefault && !supplied.contains(name))
                noticeError(SemanticErrorKind::MissingAnnotationElement, unit, annotation.range,
                            {id}, {}, std::nullopt, name);
        }
        return id;
    }

    void SemanticAnalyzer::checkAnnotationValue(const ast::Expr& expression, TypeId expected, SourceUnitId unit,
                                                ScopeId scope)
    {
        if (expected == TypeId::Invalid)
            return;
        const auto invalid = [&]
        {
            noticeError(SemanticErrorKind::InvalidAnnotationValue, unit, expression.range, {}, {expected});
        };
        const auto* array = dynamic_cast<const ast::ArrayInitializerExpr*>(&expression);
        if (const auto* arrayType = std::get_if<ArrayType>(&queryType(expected)))
        {
            if (array)
            {
                for (const auto& value : array->elements)
                    checkAnnotationValue(*value, arrayType->component, unit, scope);
            }
            else
                checkAnnotationValue(expression, arrayType->component, unit, scope);
            return;
        }
        if (array)
        {
            invalid();
            return;
        }
        const auto* declared = std::get_if<DeclaredType>(&queryType(expected));
        const auto* nested = dynamic_cast<const ast::Annotation*>(&expression);
        if (nested)
        {
            const SymbolId type = analyzeAnnotation(*nested, unit, scope);
            if (type != SymbolId::Invalid && (!declared || type != declared->declaration))
                invalid();
            return;
        }
        const TypeId actual = analyzeExpression(&expression, unit, scope);
        if (actual == TypeId::Invalid)
            return;
        bool formAllowed;
        if (declared && queryAsTypeSymbol(declared->declaration).kind == TypeDeclarationKind::Enum)
        {
            const auto binding = result.references.find(&expression);
            const auto* variable = binding == result.references.end() ? nullptr
                : std::get_if<VariableSymbol>(&querySymbol(binding->second).data);
            formAllowed = variable && variable->kind == VariableKind::EnumConstant;
        }
        else if (isType(expected, u"java.lang.Class"))
        {
            formAllowed = dynamic_cast<const ast::ClassLiteralExpr*>(&expression) != nullptr;
        }
        else
        {
            formAllowed = (std::holds_alternative<PrimitiveType>(queryType(expected))
                || isType(expected, JAVA_LANG_STRING)) && evalConstantValue(&expression, unit, scope).has_value();
        }
        if (!formAllowed || !canAssign(expression, actual, expected, unit, scope))
            invalid();
    }

    bool SemanticAnalyzer::overridesMethod(SymbolId method, SourceUnitId unit)
    {
        const SymbolRecord& symbol = querySymbol(method);
        if (jcutils::contains(symbol.modifiers, FlagType::Static) || jcutils::contains(symbol.modifiers, FlagType::Private))
            return false;
        const TypeSymbol& owner = queryAsTypeSymbol(symbol.owner);
        const auto matches = [&](SymbolId parent, bool publicOnly)
        {
            const auto& base = querySymbol(parent);
            return !jcutils::contains(base.modifiers, FlagType::Static)
                && !jcutils::contains(base.modifiers, FlagType::Private)
                && (!publicOnly || jcutils::contains(base.modifiers, FlagType::Public))
                && isMemberAccessible(parent, unit, owner.memberScope) && isSubsignature(method, parent);
        };
        const auto overridesIn = [&](TypeId type)
        {
            return std::ranges::any_of(findReceiverMembers(type, symbol.name, MemberKind::Method),
                [&](SymbolId parent) { return matches(parent, false); });
        };
        if (overridesIn(owner.superclass) || std::ranges::any_of(owner.interfaces, overridesIn))
            return true;
        if (owner.kind == TypeDeclarationKind::Interface || owner.kind == TypeDeclarationKind::Annotation)
        {
            const SymbolId object = resolveTypeSymbol(JAVA_LANG_OBJECT, unit);
            return object != SymbolId::Invalid
                && std::ranges::any_of(findMembers(object, symbol.name, MemberKind::Method),
                    [&](SymbolId parent) { return matches(parent, true); });
        }
        return false;
    }

    void SemanticAnalyzer::checkAnnotationElement(const ast::MethodDecl& method, SymbolId id, SourceUnitId unit,
                                                  ScopeId scope)
    {
        const TypeId type = queryAsExecutableSymbol(id).returnType;
        if (type == TypeId::Invalid)
            return;
        TypeId component = type;
        if (const auto* array = std::get_if<ArrayType>(&queryType(type)))
            component = array->component;
        bool valid = std::holds_alternative<PrimitiveType>(queryType(component))
            || isType(component, JAVA_LANG_STRING) || isType(component, u"java.lang.Class");
        if (const auto* declared = std::get_if<DeclaredType>(&queryType(component)))
        {
            const auto kind = queryAsTypeSymbol(declared->declaration).kind;
            valid |= kind == TypeDeclarationKind::Enum || kind == TypeDeclarationKind::Annotation;
        }
        for (ustr_view base : {JAVA_LANG_OBJECT, ustr_view(u"java.lang.annotation.Annotation")})
        {
            const SymbolId parent = resolveTypeSymbol(base, unit);
            if (parent != SymbolId::Invalid)
            {
                for (SymbolId inherited : findMembers(parent, method.name, MemberKind::Method))
                {
                    const auto& mods = querySymbol(inherited).modifiers;
                    if (queryAsExecutableSymbol(inherited).parameters.empty()
                        && (jcutils::contains(mods, FlagType::Public) || jcutils::contains(mods, FlagType::Protected)))
                        valid = false;
                }
            }
        }
        if (!valid)
            noticeError(SemanticErrorKind::InvalidAnnotationElement, unit, method.range, {id});
        else if (method.defaultValue)
            checkAnnotationValue(*method.defaultValue, type, unit, scope);
    }

    void SemanticAnalyzer::checkAnnotations(std::span<const ast::Annotation* const> annotations, SourceUnitId unit,
        ScopeId scope, std::initializer_list<ustr_view> targets, SymbolId subject)
    {
        std::unordered_set<SymbolId> seen;
        for (const ast::Annotation* annotation : annotations)
        {
            const SymbolId id = analyzeAnnotation(*annotation, unit, scope);
            if (id == SymbolId::Invalid)
                continue;
            const auto& symbol = querySymbol(id);
            AnnotationMetadata metadata;
            if (const auto* source = std::get_if<SourceDeclaration>(&symbol.origin))
            {
                const auto& type = static_cast<const ast::AnnotationDecl&>(*source->node);
                const ScopeId annotationScope = queryAsTypeSymbol(id).memberScope;
                for (const auto& modifier : type.modifiers)
                {
                    if (!modifier.annotation)
                        continue;
                    const auto& meta = *modifier.annotation;
                    const SymbolId metaType = resolveAnnotationType(meta, source->unit, annotationScope, false);
                    if (metaType == SymbolId::Invalid)
                        continue;
                    const auto& name = queryAsTypeSymbol(metaType).canonicalName;
                    metadata.repeatable |= name == u"java.lang.annotation.Repeatable";
                    if (name == u"java.lang.annotation.Retention")
                        metadata.retention = sourceRetention(meta);
                    if (name != u"java.lang.annotation.Target" || meta.arguments.empty())
                        continue;
                    auto& allowed = metadata.targets.emplace();
                    const auto add = [&](const ast::Expr* value)
                    {
                        if (const auto* member = dynamic_cast<const ast::MemberAccessExpr*>(value))
                            allowed.push_back(member->name);
                        else if (const auto* constant = dynamic_cast<const ast::NameExpr*>(value))
                            allowed.push_back(constant->name);
                    };
                    const ast::Expr* value = meta.arguments.front().value.get();
                    if (const auto* array = dynamic_cast<const ast::ArrayInitializerExpr*>(value))
                    {
                        for (const auto& element : array->elements)
                            add(element.get());
                    }
                    else
                        add(value);
                }
            }
            else if (const auto* origin = std::get_if<ClassFileDeclaration>(&symbol.origin))
            {
                ustr name = queryAsTypeSymbol(id).binaryName;
                std::ranges::replace(name, u'.', u'/');
                if (const auto* file = classpathReader.readClass(name, origin->container))
                    metadata = readAnnotationMetadata(file->file);
                if (metadata.containerDescriptor.starts_with(u'L') && metadata.containerDescriptor.ends_with(u';'))
                {
                    const auto containerName = ustr_view(metadata.containerDescriptor).substr(1, metadata.containerDescriptor.size() - 2);
                    if (const auto* file = classpathReader.readClass(containerName, origin->container))
                    {
                        const auto container = loadExternalType(containerName, unit, file->container);
                        if (container != SymbolId::Invalid)
                            queryAsTypeSymbol(container).annotationRetention = readAnnotationMetadata(file->file).retention;
                    }
                }
            }
            if (!std::ranges::any_of(targets, [&](ustr_view target)
                {
                    return metadata.targets ? jcutils::contains(*metadata.targets, target)
                        : target != u"TYPE_USE" && target != u"TYPE_PARAMETER";
                }))
                noticeError(SemanticErrorKind::InvalidAnnotationTarget, unit, annotation->range, {id});
            if (!seen.insert(id).second && !metadata.repeatable)
                noticeError(SemanticErrorKind::DuplicateAnnotation, unit, annotation->range, {id});
            auto& annotationType = queryAsTypeSymbol(id);
            annotationType.annotationRetention = metadata.retention;
            annotationType.annotationTargets = smove(metadata.targets);
            if (!metadata.containerDescriptor.empty())
                annotationType.repeatableContainerDescriptor = smove(metadata.containerDescriptor);
            if (subject == SymbolId::Invalid)
                continue;

            const auto& name = queryAsTypeSymbol(id).canonicalName;
            const auto& declaration = querySymbol(subject);
            if (name == u"java.lang.annotation.Retention")
            {
                if (const auto* type = std::get_if<TypeSymbol>(&declaration.data); type && type->kind == TypeDeclarationKind::Annotation)
                    queryAsTypeSymbol(subject).annotationRetention = sourceRetention(*annotation);
            }
            else if (name == u"java.lang.Override")
            {
                if (std::holds_alternative<ExecutableSymbol>(declaration.data)
                    && queryAsExecutableSymbol(subject).kind != ExecutableKind::Constructor
                    && !overridesMethod(subject, unit))
                    noticeError(SemanticErrorKind::InvalidOverrideAnnotation, unit, annotation->range, {subject});
            }
            else if (name == u"java.lang.FunctionalInterface")
            {
                if (std::holds_alternative<TypeSymbol>(declaration.data)
                    && (jcutils::contains(declaration.modifiers, FlagType::Sealed)
                        || !functionalSignature(addType(DeclaredType{.declaration = subject}))))
                    noticeError(SemanticErrorKind::InvalidFunctionalInterface, unit, annotation->range, {subject});
            }
            else if (name == u"java.lang.SafeVarargs")
            {
                if (const auto* method = std::get_if<ExecutableSymbol>(&declaration.data); method
                    && (!method->isVarargs || (method->kind != ExecutableKind::Constructor
                        && !jcutils::contains(declaration.modifiers, FlagType::Static)
                        && !jcutils::contains(declaration.modifiers, FlagType::Final)
                        && !(sourceLevel >= LangLevel::Nine && jcutils::contains(declaration.modifiers, FlagType::Private)))))
                    noticeError(SemanticErrorKind::InvalidSafeVarargs, unit, annotation->range, {subject});
            }
            else if (name == u"java.lang.annotation.Repeatable" && !annotation->arguments.empty()
                && std::holds_alternative<TypeSymbol>(declaration.data)
                && queryAsTypeSymbol(subject).kind == TypeDeclarationKind::Annotation)
            {
                const auto* literal = dynamic_cast<const ast::ClassLiteralExpr*>(annotation->arguments.front().value.get());
                if (!literal)
                    continue;
                const auto written = result.writtenTypes.find(&literal->type);
                if (written == result.writtenTypes.end() || written->second == TypeId::Invalid)
                    continue;
                const auto* container = std::get_if<DeclaredType>(&queryType(written->second));
                if (container)
                {
                    loadExternalMembers(container->declaration);
                    const auto containerType = queryAsTypeSymbol(container->declaration).binaryName;
                    auto descriptor = u"L" + containerType + u";";
                    std::ranges::replace(descriptor, u'.', u'/');
                    queryAsTypeSymbol(subject).repeatableContainerDescriptor = smove(descriptor);
                }
                bool hasValue = false;
                bool otherElementsHaveDefaults = true;
                if (container && queryAsTypeSymbol(container->declaration).kind == TypeDeclarationKind::Annotation)
                {
                    for (const auto& [name, entries] : queryScope(queryAsTypeSymbol(container->declaration).memberScope).methods)
                    {
                        const auto& method = queryAsExecutableSymbol(entries.front().symbol);
                        if (name == u"value")
                        {
                            if (method.returnType == TypeId::Invalid)
                                continue;
                            if (const auto* array = std::get_if<ArrayType>(&queryType(method.returnType)))
                            {
                                const auto* element = std::get_if<DeclaredType>(&queryType(array->component));
                                hasValue = element && element->declaration == subject;
                            }
                        }
                        else if (!method.hasAnnotationDefault)
                            otherElementsHaveDefaults = false;
                    }
                }
                if (!hasValue || !otherElementsHaveDefaults)
                    noticeError(SemanticErrorKind::InvalidRepeatableContainer, unit, literal->range, {subject});
            }
        }
    }

    void SemanticAnalyzer::checkAnnotations(std::span<const ast::ModifierFlag> modifiers, SourceUnitId unit, ScopeId scope,
        std::initializer_list<ustr_view> targets, SymbolId subject)
    {
        std::vector<const ast::Annotation*> annotations;
        for (const auto& modifier : modifiers)
        {
            if (modifier.annotation)
                annotations.push_back(&*modifier.annotation);
        }
        checkAnnotations(annotations, unit, scope, targets, subject);
    }

    void SemanticAnalyzer::checkAnnotations(std::span<const ast::Annotation> annotations, SourceUnitId unit, ScopeId scope,
        std::initializer_list<ustr_view> targets)
    {
        std::vector<const ast::Annotation*> pointers;
        for (const auto& annotation : annotations)
            pointers.push_back(&annotation);
        checkAnnotations(pointers, unit, scope, targets);
    }

    void SemanticAnalyzer::checkTypeAnnotations()
    {
        std::unordered_set<const ast::Annotation*> checked;
        for (std::size_t i = 0; i < typeAnnotationSites.size(); ++i)
        {
            const auto [annotations, unit, scope, parameter] = typeAnnotationSites[i];
            if (!checked.insert(&annotations.front()).second)
                continue;
            if (parameter)
                checkAnnotations(annotations, unit, scope, {u"TYPE_PARAMETER", u"TYPE_USE"});
            else
                checkAnnotations(annotations, unit, scope, {u"TYPE_USE"});
        }
    }
}
