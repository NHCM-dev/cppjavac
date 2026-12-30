#include "SemanticResult.h"
#include "main/tool/EncodingTool.h"

#include <initializer_list>

#include "main/tool/compiler/RenderText.h"

namespace javac::semantic
{
    static std::string formatDiagnostic(std::string_view pattern, std::initializer_list<std::string_view> values)
    {
        std::string text;
        for (std::string_view value : values)
        {
            const std::size_t placeholder = pattern.find("{}");
            if (placeholder == std::string_view::npos)
            {
                text.append(pattern);
                return text;
            }
            text.append(pattern.substr(0, placeholder));
            text.append(value);
            pattern.remove_prefix(placeholder + 2);
        }
        text.append(pattern);
        return text;
    }

    static std::string typeText(const SemanticResult& result, TypeId id);

    static std::string symbolText(const SemanticResult& result, SymbolId id)
    {
        const auto found = result.symbols.find(id);
        if (found == result.symbols.end())
        {
            return "<unknown>";
        }

        const SymbolRecord& symbol = found->second;
        if (const TypeSymbol* type = std::get_if<TypeSymbol>(&symbol.data))
        {
            return render::quoteAscii(type->canonicalName, '\'');
        }

        ustr name = symbol.name;
        const auto owner = result.symbols.find(symbol.owner);
        if (owner != result.symbols.end())
        {
            if (const TypeSymbol* type = std::get_if<TypeSymbol>(&owner->second.data))
            {
                name = type->canonicalName + u'.' + name;
            }
        }

        std::string text = render::quoteAscii(name, '\'');
        if (const ExecutableSymbol* method = std::get_if<ExecutableSymbol>(&symbol.data))
        {
            text += '(';
            for (std::size_t i = 0; i < method->parameters.size(); ++i)
            {
                if (i != 0)
                {
                    text += ", ";
                }
                const VariableSymbol& parameter =
                    std::get<VariableSymbol>(result.symbols.at(method->parameters[i]).data);
                text += typeText(result, parameter.type);
            }
            text += ')';
        }
        return text;
    }

    static std::string typeText(const SemanticResult& result, TypeId id)
    {
        const auto found = result.types.find(id);
        if (found == result.types.end())
        {
            return "<unknown>";
        }
        const TypeRecord& record = found->second;
        if (const PrimitiveType* type = std::get_if<PrimitiveType>(&record))
        {
            switch (*type)
            {
                case PrimitiveType::Boolean:
                    return "boolean";
                case PrimitiveType::Byte:
                    return "byte";
                case PrimitiveType::Short:
                    return "short";
                case PrimitiveType::Char:
                    return "char";
                case PrimitiveType::Int:
                    return "int";
                case PrimitiveType::Long:
                    return "long";
                case PrimitiveType::Float:
                    return "float";
                case PrimitiveType::Double:
                    return "double";
            }
        }
        if (const DeclaredType* type = std::get_if<DeclaredType>(&record))
        {
            std::string text = symbolText(result, type->declaration);
            if (!type->arguments.empty())
            {
                text += '<';
                for (std::size_t i = 0; i < type->arguments.size(); ++i)
                {
                    if (i != 0)
                    {
                        text += ", ";
                    }
                    text += typeText(result, type->arguments[i]);
                }
                text += '>';
            }
            return text;
        }
        if (const ArrayType* type = std::get_if<ArrayType>(&record))
        {
            return typeText(result, type->component) + "[]";
        }
        if (const TypeVariable* type = std::get_if<TypeVariable>(&record))
        {
            return symbolText(result, type->declaration);
        }
        if (const SpecialType* type = std::get_if<SpecialType>(&record))
        {
            if (*type == SpecialType::Null)
            {
                return "null";
            }
            if (*type == SpecialType::Void)
            {
                return "void";
            }
        }
        if (const WildcardType* type = std::get_if<WildcardType>(&record))
        {
            switch (type->kind)
            {
                case WildcardKind::Unbounded:
                    return "?";
                case WildcardKind::Extends:
                    return "? extends " + typeText(result, type->bound);
                case WildcardKind::Super:
                    return "? super " + typeText(result, type->bound);
            }
        }
        if (const CapturedType* type = std::get_if<CapturedType>(&record))
        {
            return "capture of " + typeText(result, type->wildcard);
        }
        if (const IntersectionType* type = std::get_if<IntersectionType>(&record))
        {
            std::string text;
            for (TypeId bound : type->bounds)
            {
                if (!text.empty())
                {
                    text += " & ";
                }
                text += typeText(result, bound);
            }
            return text;
        }
        return "<unknown>";
    }

    std::string SemanticError::message(const SemanticResult& result) const
    {
        const auto symbol = [&](std::size_t index)
        {
            return index < involvedSymbols.size() ? symbolText(result, involvedSymbols[index])
                                                  : std::string{"<unknown>"};
        };
        const auto type = [&](std::size_t index)
        {
            return index < involvedTypes.size() ? typeText(result, involvedTypes[index]) : std::string{"<unknown>"};
        };
        const std::string subject = name.empty() ? symbol(0) : render::quoteAscii(name, '\'');
        const auto candidates = [&]
        {
            std::string text;
            for (std::size_t i = 0; i < involvedSymbols.size(); ++i)
            {
                text += i == 0 ? "; candidates: " : ", ";
                text += symbol(i);
            }
            return text;
        };
        const auto arguments = [&]
        {
            std::string text;
            for (std::size_t i = 0; i < involvedTypes.size(); ++i)
            {
                if (i != 0)
                {
                    text += ", ";
                }
                text += type(i);
            }
            return text;
        };

        using enum SemanticErrorKind;
        switch (kind)
        {
            case CyclicTypeAlias:
                return formatDiagnostic("cyclic type alias {}", {subject});
            case InvalidLocalFunctionCapture:
                return formatDiagnostic("local function cannot capture {} unless it is final or effectively final", {subject});
            case DuplicateDeclaration:
                return formatDiagnostic("duplicate declaration of {}", {subject});
            case UnresolvedName:
                if (!involvedTypes.empty())
                {
                    return formatDiagnostic("cannot resolve {} on {}", {subject, type(0)});
                }
                return formatDiagnostic("cannot resolve {}", {name.empty() ? "the referenced name" : subject});
            case AmbiguousName:
                return formatDiagnostic("reference to {} is ambiguous{}", {subject, candidates()});
            case InaccessibleSymbol:
                return formatDiagnostic("{} is not accessible here", {subject});
            case UnreadableModule:
                return formatDiagnostic("package {} is not visible because the current module does not read module {}",
                                        {symbol(0), symbol(1)});
            case UnexportedPackage:
                return formatDiagnostic("package {} is not exported by module {} to the current module", {symbol(0), symbol(1)});
            case MissingModule:
                return formatDiagnostic("module {} could not be found", {subject});
            case MissingModulePackage:
                return formatDiagnostic("package {} is empty or does not belong to this module", {subject});
            case DuplicateModuleDirective:
                return formatDiagnostic("duplicate module directive or target {}", {subject});
            case InvalidModuleDirective:
                return formatDiagnostic("{} is not allowed in this module declaration", {subject});
            case InvalidServiceType:
                return formatDiagnostic("{} cannot be used as a module service type", {subject});
            case InvalidServiceProvider:
                return formatDiagnostic("{} is not a valid provider for service {}", {symbol(0), symbol(1)});
            case CyclicModuleDependency:
                return formatDiagnostic("cyclic module dependency involving {}", {subject});
            case SplitModulePackage:
                return formatDiagnostic("module {} sees package {} in both {} and {}",
                                        {symbol(0), symbol(1), symbol(2), symbol(3)});
            case InvalidSupertype:
                return formatDiagnostic("{} cannot be a supertype of {}", {type(0), symbol(0)});
            case CyclicInheritance:
                return formatDiagnostic("cyclic inheritance involving {}", {subject});
            case TypeMismatch:
                return formatDiagnostic("incompatible types: {} cannot be converted to {}", {type(0), type(1)});
            case InvalidOperand:
                if (involvedTypes.empty() && !name.empty())
                    return EncodingTool::utf16ToUtf8(name);
                return formatDiagnostic("invalid operand types for {}: {}", {subject, arguments()});
            case InvalidReturn:
                return formatDiagnostic("cannot return {} from a method returning {}", {type(0), type(1)});
            case InvalidTypeArgument:
                return formatDiagnostic("invalid type argument in {}", {subject});
            case TypeArgumentOutsideBound:
                return formatDiagnostic("type argument {} does not satisfy bound {} of {}", {type(0), type(1), symbol(0)});
            case NoApplicableOverload:
                return formatDiagnostic("no applicable overload of {} for arguments ({}){}", {subject, arguments(),
                                        candidates()});
            case AmbiguousOverload:
                return formatDiagnostic("ambiguous call to {} with arguments ({}){}", {subject, arguments(),
                                        candidates()});
            case DuplicateSuperinterface:
                return formatDiagnostic("{} implements or extends {} more than once", {symbol(0), symbol(1)});
            case MissingSupertype:
            {
                std::string missingType = "<unknown>";
                if (missingClassName)
                {
                    missingType = render::quoteAscii(*missingClassName, '\'');
                }
                return formatDiagnostic("cannot load supertype {} required by {}", {missingType, symbol(0)});
            }
            case InvalidPermittedSubtype:
                return formatDiagnostic("invalid permitted subtype for {}: {}", {symbol(0), symbol(1)});
            case InvalidSealedModifier:
                return formatDiagnostic("invalid sealed hierarchy modifier on {}", {subject});
            case NonStaticMember:
                return formatDiagnostic("non-static member {} cannot be used from a static context", {subject});
            case StaticInterfaceMethodQualifier:
                return formatDiagnostic("static interface method {} must be qualified by its declaring interface",
                                        {subject});
            case InvalidSuperQualifier:
                return formatDiagnostic("{} is not a valid qualifier for interface super access", {subject});
            case InvalidSuperMethod:
                return formatDiagnostic("{} cannot be called through super", {symbol(0)});
            case FinalMethodOverride:
                return formatDiagnostic("{} cannot override or hide final method {}", {symbol(0), symbol(1)});
            case WeakerMethodAccess:
                return formatDiagnostic("{} cannot reduce the visibility of inherited method {}", {symbol(0), symbol(1)});
            case StaticOverrideMismatch:
                return formatDiagnostic("{} and inherited method {} disagree on static modifiers", {symbol(0), symbol(1)});
            case IncompatibleOverrideReturn:
                return formatDiagnostic("{} returns {}, which is incompatible with {} returned by inherited method {}",
                                        {symbol(0), type(0), type(1), symbol(1)});
            case IncompatibleOverrideThrows:
                return formatDiagnostic("{} declares checked exception {}, which is not permitted by inherited method {}",
                                        {symbol(0), type(0), symbol(1)});
            case ConflictingInheritedMethods:
                return formatDiagnostic("{} inherits conflicting methods {} and {}", {symbol(0), symbol(1), symbol(2)});
            case UnimplementedAbstractMethod:
                return formatDiagnostic("{} does not implement abstract method {}", {symbol(0), symbol(1)});
            case InvalidCondition:
                return formatDiagnostic("condition must have type boolean, found {}", {type(0)});
            case IllegalForwardReference:
                return formatDiagnostic("illegal forward reference to {}", {subject});
            case AssignmentToFinal:
                return formatDiagnostic("cannot assign a value to final variable {}", {subject});
            case MissingReturn:
                return formatDiagnostic("missing return value in {}", {subject});
            case InvalidJump:
                return formatDiagnostic("{} has no matching target", {subject});
            case InvalidGoto:
                return formatDiagnostic("goto {} requires a unique label reachable without entering a protected or structured statement", {subject});
            case InvalidCast:
                return formatDiagnostic("cannot cast {} to {}", {type(0), type(1)});
            case InvalidInstantiation:
                return formatDiagnostic("{} cannot be instantiated here", {type(0)});
            case MissingEnclosingInstance:
                return formatDiagnostic("an enclosing instance of {} is required to instantiate {}", {symbol(0), type(0)});
            case InvalidEnclosingQualifier:
                return formatDiagnostic("{} cannot be instantiated with an enclosing instance", {type(0)});
            case InvalidInitializer:
                return involvedTypes.empty() ? "array initializer requires an array target type"
                    : formatDiagnostic("array initializer cannot initialize a value of type {}", {type(0)});
            case InvalidCollectionEntry:
                return "map initializer entries must have the form {key, value}";
            case InvalidRecordInitializerArity:
                return formatDiagnostic("record initializer for {} requires {} component value(s)",
                    {type(0), EncodingTool::utf16ToUtf8(name)});
            case MissingRecordInitializerConstructor:
                return formatDiagnostic("record initializer for {} requires an available, accessible canonical constructor",
                    {type(0)});
            case InvalidRecordDesignator:
                return formatDiagnostic("unknown record component {}", {subject});
            case DuplicateRecordDesignator:
                return formatDiagnostic("record component {} is initialized more than once", {subject});
            case MissingRecordDesignator:
                return formatDiagnostic("missing initializer for record component {}", {subject});
            case InvalidStructureBinding:
                return formatDiagnostic("cannot bind {} components from {}", {EncodingTool::utf16ToUtf8(name), type(0)});
            case InvalidInferredLocalType:
                return formatDiagnostic("cannot infer a local variable type from {}", {type(0)});
            case InitializerCannotComplete:
                return "initializer must be able to complete normally";
            case UnreachableStatement:
                return "unreachable statement";
            case InvalidSwitchSelector:
                return formatDiagnostic("{} cannot be used as the type of a switch selector", {type(0)});
            case InvalidCaseLabel:
                return formatDiagnostic("case label must be a constant compatible with {}", {type(0)});
            case DuplicateCaseLabel:
                return "duplicate switch label";
            case InvalidThrownType:
                return formatDiagnostic("{} is not a subtype of java.lang.Throwable", {type(0)});
            case UnhandledCheckedException:
                return formatDiagnostic("unhandled checked exception {}; catch it or declare it in a throws clause",
                                        {type(0)});
            case InvalidResourceType:
                return formatDiagnostic("resource type {} does not implement java.lang.AutoCloseable", {type(0)});
            case UnreachableCatch:
                return formatDiagnostic("exception {} is never thrown by the corresponding try statement", {type(0)});
            case ShadowedCatch:
                return formatDiagnostic("exception {} has already been caught by {}", {type(0), type(1)});
            case RelatedCatchAlternatives:
                return formatDiagnostic("multi-catch alternatives {} and {} cannot be subtypes of one another", {type(0), type(1)});
            case InvalidLambda:
                return formatDiagnostic("lambda does not match functional interface {}", {type(0)});
            case UninitializedLocal:
                return formatDiagnostic("variable {} might not have been initialized", {subject});
            case InvalidMethodReference:
                return formatDiagnostic("method reference {} does not match functional interface {}", {subject, type(0)});
            case ReassignedBlankFinal:
                return formatDiagnostic("variable {} might already have been assigned", {subject});
            case InvalidLambdaCapture:
                return formatDiagnostic("variable {} referenced from a lambda must be final or effectively final",
                    {subject});
            case InvalidClassCapture:
                return formatDiagnostic("variable {} referenced from an inner class must be final or effectively final",
                    {subject});
            case RecursiveConstructor:
                return "recursive constructor invocation";
            case InvalidIntersectionBound:
                return formatDiagnostic("invalid or repeated interface bound {} in intersection type", {type(0)});
            case MisplacedConstructorInvocation:
                return "explicit constructor invocation is not allowed here";
            case DuplicateConstructorInvocation:
                return "redundant explicit constructor invocation";
            case InvalidAnnotationType:
                return formatDiagnostic("{} is not an annotation type", {symbol(0)});
            case InvalidAnnotationTarget:
                return formatDiagnostic("annotation {} is not applicable here", {symbol(0)});
            case DuplicateAnnotation:
                return formatDiagnostic("duplicate annotation {}", {symbol(0)});
            case UnknownAnnotationElement:
                return formatDiagnostic("annotation {} has no element {}", {symbol(0), subject});
            case DuplicateAnnotationElement:
                return formatDiagnostic("duplicate annotation element {}", {subject});
            case MissingAnnotationElement:
                return formatDiagnostic("annotation {} is missing a value for {}", {symbol(0), subject});
            case InvalidAnnotationValue:
                return formatDiagnostic("annotation value must be a constant, enum constant, class literal, or annotation compatible with {}", {type(0)});
            case InvalidDefaultParameter:
                return formatDiagnostic("invalid default parameter: {}", {subject});
            case InvalidAnnotationElement:
                return formatDiagnostic("invalid declaration of annotation element {}", {symbol(0)});
            case DuplicateAnnotationTarget:
                return formatDiagnostic("repeated annotation target {}", {symbol(0)});
            case InvalidRepeatableContainer:
                return formatDiagnostic("invalid containing annotation for repeatable annotation {}", {symbol(0)});
            case InvalidOverrideAnnotation:
                return "method does not override or implement a method from a supertype";
            case InvalidFunctionalInterface:
                return formatDiagnostic("{} is not a functional interface", {symbol(0)});
            case InvalidSafeVarargs:
                return "@SafeVarargs requires a varargs constructor or a static, final, or Java 9+ private varargs method";
            case InvalidClassLiteral:
                return formatDiagnostic("{} cannot be used in a class literal", {type(0)});
        }
        return "semantic error";
    }
} // namespace javac::semantic
