#include "WarningAnalysis.h"

#include <algorithm>
#include <set>
#include <unordered_set>

#include "main/Compiler.h"
#include "main/ast/transformer/LoweringWalker.h"
#include "main/tool/EncodingTool.h"
#include "main/tool/FileIoTool.h"
#include "main/util/ExceptionUtil.h"
#include "main/util/PrintUtil.h"

namespace javac::semantic
{
    namespace
    {
        using namespace ast;
        using W = Warning;
        using Modifiers = std::vector<ModifierFlag>;

        std::string utf8(ustr_view value) { return EncodingTool::utf16ToUtf8(value); }

        const Modifiers& modifiers(const Decl& node)
        {
            static const Modifiers none;
            if (const auto* type = dynamic_cast<const TypeDecl*>(&node)) return type->modifiers;
            if (const auto* var = dynamic_cast<const VariableDecl*>(&node)) return var->modifiers;
            if (const auto* arg = dynamic_cast<const ParameterDecl*>(&node)) return arg->modifiers;
            if (const auto* method = dynamic_cast<const MethodDecl*>(&node)) return method->modifiers;
            if (const auto* ctor = dynamic_cast<const ConstructorDecl*>(&node)) return ctor->modifiers;
            return none;
        }

        const Annotation* annotation(const Modifiers& mods, ustr_view name)
        {
            for (const auto& mod : mods)
                if (mod.annotation && (mod.annotation->name == name
                    || mod.annotation->name == u"java.lang." + ustr(name)))
                    return &*mod.annotation;
            return nullptr;
        }

        // A conservative completion test for fallthrough and finally diagnostics.
        bool abrupt(const Statement* node)
        {
            if (const auto* block = dynamic_cast<const BlockStatement*>(node))
                return !block->statements.empty() && abrupt(block->statements.back().get());
            if (const auto* branch = dynamic_cast<const IfStatement*>(node))
                return abrupt(branch->thenBranch.get()) && abrupt(branch->elseBranch.get());
            if (const auto* guarded = dynamic_cast<const TryStatement*>(node))
                return abrupt(guarded->finallyBlock.get()) || (abrupt(guarded->tryBlock.get())
                    && std::ranges::all_of(guarded->catches, [](const auto& c) { return abrupt(c.body.get()); }));
            return dynamic_cast<const ReturnStatement*>(node) || dynamic_cast<const ThrowStatement*>(node)
                || dynamic_cast<const ContinueStatement*>(node) || dynamic_cast<const BreakStatement*>(node)
                || dynamic_cast<const YieldStatement*>(node) || dynamic_cast<const GotoStatement*>(node);
        }

        struct Diagnostic
        {
            Warning kind;
            opt<SourceRange> range;
            std::string text;
        };

        // Walk the original syntax while semantic IDs are still valid. No generated
        // bytecode, lowered expressions or synthesized constructors participate.
        class WarningAnalysis final : public LoweringWalker
        {
            const JavacConfig& config;
            CompileRtData& data;
            const SemanticResult& sem;
            ApiMetadata api;
            std::unordered_set<SymbolId> used;
            std::unordered_set<SymbolId> fileUses;
            std::unordered_set<SymbolId> resources;
            std::set<Warning> suppressed;
            std::map<ustr, ustr> outputs;
            std::vector<Diagnostic> pending;
            std::set<std::pair<size_t, Warning>> reported;
            const SourceUnit* unit = nullptr;
            ustr_view source;
            SymbolId owner = SymbolId::Invalid;
            SymbolId executable = SymbolId::Invalid;
            bool indexing = false;

            bool enabled(W kind) const { return config.warnings.enabled(kind) && !suppressed.contains(kind); }

            void warn(W kind, const ASTNode& node, std::string message)
            {
                if (!enabled(kind) || !node.range || node.range->begin.offsetInFile > source.size()) return;
                if (reported.emplace(node.range->begin.offsetInFile, kind).second)
                    pending.push_back({kind, node.range, std::move(message)});
            }

            void report(W kind, std::string message, opt<SourceRange> location = {})
            {
                if (!enabled(kind)) return;
                const bool error = config.warnings.asError(kind);
                message += " [-W" + std::string(warningInfo(kind).name) + "]";
                (error ? data.errors : data.warnings).push_back(message);
                if (location)
                    jcutils::printDiagnostic(error ? jcutils::DiagnosticSeverity::Error : jcutils::DiagnosticSeverity::Warning,
                        unit->file, message, location, source);
                else if (error) jcutils::printErrorBy(message);
                else jcutils::printWarningBy(message);
            }

            SymbolId declared(const ASTNode& node) const
            {
                return sem.findDeclarationId(node).value_or(SymbolId::Invalid);
            }

            SymbolId reference(const ASTNode* node) const
            {
                if (!node) return SymbolId::Invalid;
                if (const auto* call = sem.findInvocation(*node))
                    if (const auto* id = std::get_if<SymbolId>(&call->target)) return *id;
                return sem.findReferenceId(*node).value_or(SymbolId::Invalid);
            }

            bool has(SymbolId id, FlagType flag) const
            {
                const auto* symbol = sem.findSymbol(id);
                return symbol && jcutils::contains(symbol->modifiers, flag);
            }

            TypeId type(const Expr* expr) const
            {
                const auto* info = expr ? sem.findExpression(*expr) : nullptr;
                return info ? info->type : TypeId::Invalid;
            }

            TypeId type(const TypeNode& node) const
            {
                return sem.findWrittenTypeId(node).value_or(TypeId::Invalid);
            }

            const DeclaredType* named(TypeId id) const { return std::get_if<DeclaredType>(sem.findType(id)); }

            ustr_view name(TypeId id) const
            {
                const auto* use = named(id);
                const auto* symbol = use ? sem.findTypeSymbol(use->declaration) : nullptr;
                return symbol ? ustr_view(symbol->canonicalName) : ustr_view{};
            }

            opt<PrimitiveType> primitive(TypeId id) const
            {
                if (const auto* p = std::get_if<PrimitiveType>(sem.findType(id))) return *p;
                return unboxedPrimitiveType(name(id));
            }

            bool same(TypeId a, TypeId b) const
            {
                if (a == TypeId::Invalid || b == TypeId::Invalid) return false;
                if (a == b) return true;
                const auto* x = named(a);
                const auto* y = named(b);
                return x && y && x->declaration == y->declaration && x->isRaw == y->isRaw
                    && x->arguments == y->arguments && x->enclosingType == y->enclosingType;
            }

            bool losesTypeArguments(TypeId src, TypeId dest) const
            {
                if (same(src, dest) || reifiable(dest)) return false;
                if (const auto* special = std::get_if<SpecialType>(sem.findType(src)); special && *special == SpecialType::Null)
                    return false;
                const auto* from = named(src);
                if (!from || from->isRaw || from->arguments.empty()) return true;
                return std::ranges::any_of(from->arguments, [&](TypeId arg)
                {
                    return std::get_if<CapturedType>(sem.findType(arg)) || std::get_if<WildcardType>(sem.findType(arg));
                });
            }

            bool reifiable(TypeId id) const
            {
                if (const auto* array = std::get_if<ArrayType>(sem.findType(id))) return reifiable(array->component);
                if (const auto* use = named(id))
                    return std::ranges::all_of(use->arguments, [&](TypeId t)
                    {
                        const auto* arg = std::get_if<WildcardType>(sem.findType(t));
                        return arg && arg->kind == WildcardKind::Unbounded;
                    });
                return !std::get_if<TypeVariable>(sem.findType(id));
            }

            const ConstantValue* constant(const Expr* expr) const
            {
                const auto* info = expr ? sem.findExpression(*expr) : nullptr;
                return info && info->constantValue ? &*info->constantValue : nullptr;
            }

            opt<jlong> integer(const Expr* expr) const
            {
                if (const auto* value = constant(expr))
                    return std::visit([](auto n) -> opt<jlong>
                    {
                        if constexpr (std::is_integral_v<decltype(n)>) return static_cast<jlong>(n);
                        return std::nullopt;
                    }, *value);
                return {};
            }

            std::vector<SymbolId> hierarchy(SymbolId root) const
            {
                std::vector<SymbolId> ids{root};
                for (size_t i = 0; i < ids.size(); ++i)
                {
                    const auto* t = sem.findTypeSymbol(ids[i]);
                    if (!t) continue;
                    const auto include = [&](TypeId id)
                    {
                        if (const auto* use = named(id); use && !jcutils::contains(ids, use->declaration))
                            ids.push_back(use->declaration);
                    };
                    include(t->superclass);
                    for (auto id : t->interfaces) include(id);
                }
                return ids;
            }

            void suppress(const Modifiers& mods)
            {
                for (const auto& mod : mods)
                    if (mod.annotation) fileUses.insert(reference(&*mod.annotation));
                const auto* ann = annotation(mods, u"SuppressWarnings");
                if (!ann) return;
                const auto apply = [&](auto&& self, const Expr& expr) -> void
                {
                    if (const auto* array = dynamic_cast<const ArrayInitializerExpr*>(&expr))
                    {
                        for (const auto& element : array->elements) self(self, *element);
                        return;
                    }
                    const auto* literal = dynamic_cast<const StringExpr*>(&expr);
                    const auto* value = literal ? &literal->value : std::get_if<ustr>(constant(&expr));
                    if (!value) return;
                    const auto key = utf8(*value);
                    bool known = false;
                    for (const auto& item : warningList)
                        if (key == "all" || matchesWarning(key, item.id))
                        {
                            suppressed.insert(item.id);
                            known = true;
                        }
                    if (!known && !indexing) warn(W::UnknownSuppression, expr, "Unknown warning name '" + key + "'");
                };
                for (const auto& arg : ann->arguments) if (arg.value) apply(apply, *arg.value);
            }

            void index(const Decl& node);
            void use(const ASTNode& site, SymbolId id);
            void checkType(const TypeNode& syntax, bool publicApi = false);
            void conversion(const Expr& expr, TypeId target);
            void checkClass(const TypeDecl& node);
            void checkMethod(const MethodDecl& method);
            void checkVariable(const VariableDecl& variable);
            void checkName(const ASTNode& node, ustr_view text, W unused);
            void checkSwitch(const Expr& selector, const std::vector<SwitchCase>& cases, bool statement);
            void checkBinary(const BinaryExpr& binary);
            void checkCall(const CallExpr& call);
            void checkImports();
            void checkModule(const ModuleDecl& module);
            void checkOptions();
            bool exported(SymbolId package) const;
            void declaration(Decl& node) override;
            void parameters(const std::vector<uptr<ParameterDecl>>& params) override;
            void expression(uptr<Expr>& expr) override;
            void statement(Statement* node) override;
            void condition(uptr<Expr>& expr) override;

        public:
            WarningAnalysis(const JavacConfig& config, CompileRtData& data, ApiMetadata metadata)
                : config(config), data(data), sem(data.semanticResult), api(std::move(metadata)) {}
            void run();
        };

        void WarningAnalysis::index(const Decl& node)
        {
            ApiFlags flags;
            if (const auto* marker = annotation(modifiers(node), u"Deprecated"))
            {
                flags.deprecated = true;
                for (const auto& arg : marker->arguments)
                    if (arg.name == u"forRemoval" && arg.value)
                    {
                        if (const auto* b = dynamic_cast<const BooleanExpr*>(arg.value.get())) flags.removal = b->value;
                        else if (const auto* value = std::get_if<jboolean>(constant(arg.value.get()))) flags.removal = *value;
                    }
            }
            if (node.range && data.docComments.contains(unit->file))
            {
                const auto& comments = data.docComments.at(unit->file);
                auto end = node.range->begin.offsetInFile;
                auto it = std::ranges::lower_bound(comments, end, {}, [](const SourceRange& r)
                    { return r.begin.offsetInFile; });
                bool nearest = true;
                while (it != comments.begin())
                {
                    const auto& range = *--it;
                    const auto offset = range.begin.offsetInFile;
                    if (range.end.offsetInFile > end ||
                        source.substr(range.end.offsetInFile, end - range.end.offsetInFile).find_first_not_of(u" \r\n\t\f") != ustr_view::npos)
                        break;
                    if (!nearest && enabled(W::DanglingDocComments))
                        pending.push_back({W::DanglingDocComments, range, "Documentation comment is displaced by a later comment"});
                    const auto comment = source.substr(offset, range.end.offsetInFile - offset);
                    const auto tag = comment.find(u"@deprecated");
                    const bool documented = tag != comment.npos && tag + 11 < comment.size()
                        && ustr_view(u" \t\r\n*").find(comment[tag + 11]) != comment.npos;
                    if (nearest && documented && !flags.deprecated)
                    {
                        flags.deprecated = true;
                        warn(W::DepAnn, node, "Declaration documented as deprecated is missing @Deprecated");
                    }
                    nearest = false;
                    end = offset;
                }
            }
            if (flags.deprecated)
            {
                if (const auto* field = dynamic_cast<const FieldDecl*>(&node))
                    for (const auto& item : field->declarators) api[declared(item)] = flags;
                else if (const auto id = declared(node); id != SymbolId::Invalid) api[id] = flags;
            }
        }

        void WarningAnalysis::use(const ASTNode& site, SymbolId id)
        {
            const auto* symbol = sem.findSymbol(id);
            if (!symbol) return;
            fileUses.insert(id);
            if (const auto* type = sem.findTypeSymbol(id))
            {
                if (const auto* origin = std::get_if<SourceDeclaration>(&symbol->origin);
                    origin && sem.findPackage(symbol->owner) && origin->unit != SourceUnitId::Invalid)
                {
                    const auto* other = sem.findSourceUnit(origin->unit);
                    if (other && other != unit && other->file.fsPath().stem() != fs::path(symbol->name))
                        warn(W::AuxiliaryClass, site, "Auxiliary type '" + utf8(type->canonicalName)
                            + "' is declared in " + other->file.string());
                }
            }
            const auto found = api.find(id);
            if (found == api.end()) return;
            const auto& flags = found->second;
            const auto* enclosing = sem.findTypeSymbol(symbol->owner);
            const auto label = "'" + (enclosing ? utf8(enclosing->canonicalName) + "." : "") + utf8(symbol->name) + "'";
            if (flags.removal) warn(W::Removal, site, label + " is deprecated and marked for removal");
            else if (flags.deprecated && owner != id && owner != symbol->owner)
                warn(W::Deprecation, site, label + " is deprecated");
            if (flags.preview) warn(W::Preview, site, label + " depends on a preview feature");
            if (flags.restricted) warn(W::Restricted, site, "Use of restricted method " + label);
            if (flags.malformed) warn(W::Classfile, site, "Invalid class file version or annotation metadata on " + label);
        }

        bool WarningAnalysis::exported(SymbolId package) const
        {
            const auto* module = sem.findModule(unit->module);
            return module && std::ranges::any_of(module->exports, [&](const auto& entry)
                { return entry.package == package; });
        }

        void WarningAnalysis::checkType(const TypeNode& syntax, bool publicApi)
        {
            if (syntax.elementType) checkType(*syntax.elementType, publicApi);
            if (const auto* useType = named(type(syntax)))
            {
                const auto id = useType->declaration;
                use(syntax, id);
                const auto& symbol = sem.requireSymbol(id);
                if (useType->isRaw && !syntax.nameParts.empty() && !syntax.nameParts.back().diamond)
                    warn(W::Rawtypes, syntax, "Raw use of generic type '" + utf8(symbol.name) + "' without type arguments");
                if (publicApi && exported(unit->package))
                {
                    const auto* origin = std::get_if<SourceDeclaration>(&symbol.origin);
                    const auto* other = origin ? sem.findSourceUnit(origin->unit) : nullptr;
                    if (other && other->module == unit->module && (!has(id, FlagType::Public) || !exported(other->package)))
                        warn(W::Exports, syntax, "Exported API exposes inaccessible type '" + utf8(symbol.name) + "'");
                }
            }
            for (const auto& part : syntax.nameParts)
            {
                fileUses.insert(reference(&part));
                for (const auto& arg : part.typeArguments)
                    if (arg.type) checkType(*arg.type, publicApi);
            }
        }

        void WarningAnalysis::conversion(const Expr& expr, TypeId target)
        {
            const auto* from = named(type(&expr));
            const auto* to = named(target);
            if (from && from->isRaw && to && !to->arguments.empty() && !reifiable(target))
                warn(W::Unchecked, expr, "Unchecked conversion from raw '" + utf8(name(type(&expr)))
                    + "' to parameterized '" + utf8(name(target)) + "'");
            const auto* value = unparenthesizedExpr(&expr);
            const auto* binary = dynamic_cast<const ArithmeticExpr*>(value);
            const auto dest = primitive(target);
            const auto src = primitive(type(value));
            if (binary && binary->op == ArithmeticOp::Divide && src && *src <= PrimitiveType::Long
                && dest && *dest >= PrimitiveType::Float)
                warn(W::IntegerDivision, expr, "Integer division discards the fraction before floating-point conversion");
        }

        void WarningAnalysis::checkName(const ASTNode& node, ustr_view text, W unused)
        {
            const auto id = declared(node);
            if (id == SymbolId::Invalid || text.empty() || text == u"_" || text.starts_with(u"cppjavac-")) return;
            if (!used.contains(id) && !resources.contains(id))
                warn(unused, node, "Unused " + std::string(unused == W::UnusedField ? "private field" :
                    unused == W::UnusedMethod ? "private method" : unused == W::UnusedParameter ? "parameter" : "local variable")
                    + " '" + utf8(text) + "'");
            if (unused == W::UnusedField || unused == W::UnusedMethod) return;
            if (const auto* enclosing = sem.findTypeSymbol(owner))
            {
                const auto& fields = sem.requireScope(enclosing->memberScope).variables;
                if (fields.contains(ustr(text)) && enclosing->kind != TypeDeclarationKind::Record)
                    warn(W::Shadow, node, "'" + utf8(text) + "' hides a field of the enclosing class");
            }
        }

        void WarningAnalysis::checkVariable(const VariableDecl& variable)
        {
            const auto* field = dynamic_cast<const FieldDecl*>(&variable);
            const auto first = variable.declarators.empty() ? SymbolId::Invalid : declared(variable.declarators.front());
            checkType(variable.type, field && (has(first, FlagType::Public) || has(first, FlagType::Protected)));
            for (const auto& item : variable.declarators)
            {
                const auto id = declared(item);
                const auto* symbol = sem.findVariable(id);
                if (!symbol) continue;
                if (field && has(id, FlagType::Private) && item.name != u"serialVersionUID")
                    checkName(item, item.name, W::UnusedField);
                if (!field && symbol->kind == VariableKind::Local)
                    checkName(item, item.name, W::UnusedVariable);
                if (item.initializer) conversion(*item.initializer, symbol->type);
            }
        }

        void WarningAnalysis::checkClass(const TypeDecl& node)
        {
            const auto* symbol = sem.findTypeSymbol(owner);
            if (!symbol) return;
            auto binary = symbol->binaryName;
            std::ranges::transform(binary, binary.begin(), [](char16_t c) -> char16_t
                { return c >= u'A' && c <= u'Z' ? c + (u'a' - u'A') : c; });
            auto [found, inserted] = outputs.try_emplace(binary, symbol->binaryName);
            if (!inserted && found->second != symbol->binaryName)
                warn(W::OutputFileClash, node, "Class file name differs from '" + utf8(found->second) + "' only by case");

            const auto bounds = [&](const auto& params)
            {
                for (const auto& param : params) for (const auto& bound : param.bounds) checkType(bound);
            };
            if (const auto* cls = dynamic_cast<const ClassDecl*>(&node))
            {
                bounds(cls->typeParameters);
                if (cls->superClass) checkType(*cls->superClass);
                for (const auto& t : cls->interfaces) checkType(t);
                for (const auto& t : cls->permittedTypes) checkType(t);
                if (exported(unit->package) && (has(owner, FlagType::Public) || has(owner, FlagType::Protected))
                    && std::ranges::none_of(node.members, [](const auto& m) { return dynamic_cast<ConstructorDecl*>(m.get()); }))
                    warn(W::MissingExplicitCtor, node, "Exported class exposes an implicit constructor");
            }
            if (const auto* iface = dynamic_cast<const InterfaceDecl*>(&node))
            {
                bounds(iface->typeParameters);
                for (const auto& t : iface->superInterfaces) checkType(t);
                for (const auto& t : iface->permittedTypes) checkType(t);
            }
            if (const auto* record = dynamic_cast<const RecordDecl*>(&node))
            {
                bounds(record->typeParameters);
                for (const auto& part : record->components) checkType(part.type, true);
                for (const auto& t : record->interfaces) checkType(t);
            }
            if (const auto* e = dynamic_cast<const EnumDecl*>(&node))
                for (const auto& t : e->interfaces) checkType(t);
            if (symbol->kind != TypeDeclarationKind::Class) return;

            bool equals = false, hash = false;
            const VariableDeclarator* serial = nullptr;
            for (const auto& member : node.members)
            {
                if (const auto* method = dynamic_cast<const MethodDecl*>(member.get()))
                {
                    if (method->name == u"equals" && method->parameters.size() == 1)
                    {
                        const auto* parameter = sem.findVariable(declared(*method->parameters.front()));
                        equals |= parameter && name(parameter->type) == u"java.lang.Object";
                    }
                    hash |= method->name == u"hashCode" && method->parameters.empty();
                }
                if (const auto* fields = dynamic_cast<const FieldDecl*>(member.get()))
                    for (const auto& item : fields->declarators)
                        if (item.name == u"serialVersionUID") serial = &item;
            }
            if (equals && !hash)
                warn(W::Overrides, node, "Class declares equals(Object) without declaring hashCode()");
            if (enabled(W::Serial))
            {
                const auto ancestors = hierarchy(owner);
                if (std::ranges::any_of(ancestors, [&](SymbolId id)
                    { const auto* t = sem.findTypeSymbol(id); return t && t->canonicalName == u"java.io.Serializable"; }))
                {
                    if (!serial)
                        warn(W::Serial, node, "Serializable class '" + utf8(node.name) + "' has no serialVersionUID");
                    else
                    {
                        const auto id = declared(*serial);
                        const auto* field = sem.findVariable(id);
                        if (!field || !has(id, FlagType::Static) || !has(id, FlagType::Final)
                            || !std::get_if<PrimitiveType>(sem.findType(field->type)) || primitive(field->type) != PrimitiveType::Long)
                            warn(W::Serial, *serial, "serialVersionUID must be a static final long");
                    }
                }
            }
        }

        void WarningAnalysis::checkMethod(const MethodDecl& method)
        {
            const auto id = declared(method);
            const auto* fn = sem.findExecutable(id);
            if (!fn) return;
            checkType(method.returnType, has(id, FlagType::Public) || has(id, FlagType::Protected));
            for (const auto& t : method.thrownTypes) checkType(t);
            for (const auto& p : method.typeParameters) for (const auto& t : p.bounds) checkType(t);
            if (has(id, FlagType::Private) && method.name != u"readObject" && method.name != u"writeObject")
                checkName(method, method.name, W::UnusedMethod);
            if (!enabled(W::Overloads) && !enabled(W::MissingOverride) && !enabled(W::Overrides)) return;
            const auto functionalArity = [&](TypeId t) -> opt<size_t>
            {
                const auto* use = named(t);
                const auto* iface = use ? sem.findTypeSymbol(use->declaration) : nullptr;
                if (!iface || iface->kind != TypeDeclarationKind::Interface) return {};
                opt<size_t> arity;
                for (const auto& [key, entries] : sem.requireScope(iface->memberScope).methods)
                    for (const auto& entry : entries)
                        if (has(entry.symbol, FlagType::Abstract))
                        {
                            if (arity) return {};
                            arity = sem.requireExecutable(entry.symbol).parameters.size();
                        }
                return arity;
            };
            for (const auto parent : hierarchy(owner))
            {
                const auto* cls = sem.findTypeSymbol(parent);
                if (!cls) continue;
                const auto& methods = sem.requireScope(cls->memberScope).methods;
                const auto found = methods.find(method.name);
                if (found == methods.end()) continue;
                for (const auto& candidate : found->second)
                {
                    const auto other = candidate.symbol;
                    const auto* base = sem.findExecutable(other);
                    if (id == other || !base || fn->parameters.size() != base->parameters.size()) continue;
                    size_t different = 0;
                    bool functional = false;
                    for (size_t i = 0; i < fn->parameters.size(); ++i)
                    {
                        const auto a = sem.requireVariable(fn->parameters[i]).type;
                        const auto b = sem.requireVariable(base->parameters[i]).type;
                        if (same(a, b)) continue;
                        ++different;
                        if (enabled(W::Overloads) && parent == owner)
                            if (auto arity = functionalArity(a)) functional = arity == functionalArity(b);
                    }
                    if (parent == owner && id > other && different == 1 && functional)
                        warn(W::Overloads, method, "Overloads of '" + utf8(method.name) + "' may be ambiguous for a lambda");
                    if (parent == owner || different || has(other, FlagType::Private)
                        || has(other, FlagType::Static) || has(id, FlagType::Static)) continue;
                    if (!annotation(method.modifiers, u"Override"))
                        warn(W::MissingOverride, method, "Method overrides an inherited method without @Override");
                    if (fn->isVarargs != base->isVarargs)
                        warn(W::Overrides, method, "Overriding method changes the variable-arity convention");
                }
            }
        }

        void WarningAnalysis::declaration(Decl& node)
        {
            if (!node.range && (dynamic_cast<FieldDecl*>(&node) || dynamic_cast<MethodDecl*>(&node)
                || dynamic_cast<ConstructorDecl*>(&node))) return;
            auto saved = suppressed;
            if (indexing)
            {
                if (config.warnings.enabled(W::DepAnn) || config.warnings.enabled(W::DanglingDocComments))
                    suppress(modifiers(node));
                index(node);
                LoweringWalker::declaration(node);
                suppressed = std::move(saved);
                return;
            }
            const auto oldOwner = owner, oldExecutable = executable;
            const auto& mods = modifiers(node);
            suppress(mods);
            if (annotation(mods, u"Deprecated")) suppressed.insert(W::Deprecation);
            for (const auto& mod : mods)
                if (mod.flagType == FlagType::Strictfp && config.sourceLangLevel >= LangLevel::Seventeen)
                    warn(W::Strictfp, mod, "All floating-point expressions are already strict since Java 17");
            if (auto* cls = dynamic_cast<TypeDecl*>(&node))
            {
                owner = declared(node);
                executable = SymbolId::Invalid;
                checkClass(*cls);
            }
            else if (auto* variable = dynamic_cast<VariableDecl*>(&node)) checkVariable(*variable);
            else if (auto* method = dynamic_cast<MethodDecl*>(&node))
            {
                executable = declared(node);
                checkMethod(*method);
            }
            else if (auto* ctor = dynamic_cast<ConstructorDecl*>(&node))
            {
                executable = declared(node);
                for (const auto& t : ctor->thrownTypes) checkType(t);
            }
            if (const auto* fn = sem.findExecutable(executable); fn && declared(node) == executable
                && fn->isVarargs && !fn->parameters.empty())
            {
                const bool safe = annotation(mods, u"SafeVarargs");
                const auto last = fn->parameters.back();
                if (!reifiable(sem.requireVariable(last).type))
                {
                    if (!safe) warn(W::Unchecked, node, "Possible heap pollution from a non-reifiable varargs parameter");
                }
                else if (safe) warn(W::Varargs, node, "Redundant @SafeVarargs on a reifiable element type");
            }
            LoweringWalker::declaration(node);
            owner = oldOwner;
            executable = oldExecutable;
            suppressed = std::move(saved);
        }

        void WarningAnalysis::parameters(const std::vector<uptr<ParameterDecl>>& params)
        {
            if (!indexing)
                for (const auto& arg : params)
                {
                    auto saved = suppressed;
                    suppress(arg->modifiers);
                    if (arg->type) checkType(*arg->type, has(executable, FlagType::Public) || has(executable, FlagType::Protected));
                    if (arg->range && !has(executable, FlagType::Abstract) && !has(executable, FlagType::Native))
                        checkName(*arg, arg->name, W::UnusedParameter);
                    suppressed = std::move(saved);
                }
            LoweringWalker::parameters(params);
        }

        void WarningAnalysis::checkSwitch(const Expr& selector, const std::vector<SwitchCase>& cases, bool statement)
        {
            bool hasDefault = false;
            std::unordered_set<SymbolId> constants;
            const SwitchCase* previous = nullptr;
            for (const auto& arm : cases)
            {
                if (previous && !previous->statements.empty() && !abrupt(previous->statements.back().get())
                    && !arm.labels.empty())
                    warn(W::Fallthrough, arm.labels.front(), "Execution may fall through to this switch label");
                for (const auto& label : arm.labels)
                {
                    hasDefault |= label.hasDefault;
                    for (const auto& key : label.caseExprs) constants.insert(reference(key.get()));
                }
                previous = &arm;
            }
            if (statement && !hasDefault) warn(W::SwitchDefault, selector, "Switch has no default label");
            if (const auto* use = named(type(&selector)))
                for (const auto id : sem.requireTypeSymbol(use->declaration).enumConstants)
                    if (!constants.contains(id))
                    {
                        warn(W::SwitchEnum, selector, "Switch does not explicitly handle enum constant '"
                            + utf8(sem.requireSymbol(id).name) + "'");
                        break;
                    }
        }

        void WarningAnalysis::statement(Statement* node)
        {
            if (!node || indexing) return LoweringWalker::statement(node);
            if (auto* block = dynamic_cast<BlockStatement*>(node))
            {
                for (const auto& stmt : block->statements)
                    if (dynamic_cast<EmptyStatement*>(stmt.get()))
                        warn(W::RedundantSemicolon, *stmt, "Standalone empty statement");
            }
            else if (auto* branch = dynamic_cast<IfStatement*>(node))
            {
                if (dynamic_cast<EmptyStatement*>(branch->thenBranch.get()))
                    warn(W::Empty, *branch->thenBranch, "Empty statement after if");
                for (auto* arm : {branch->thenBranch.get(), branch->elseBranch.get()})
                    if (const auto* block = dynamic_cast<BlockStatement*>(arm); block && block->statements.empty())
                        warn(W::EmptyBlock, *arm, "Empty branch block");
                if (std::get_if<jboolean>(constant(branch->condition.get())))
                    warn(W::ConstantCondition, *branch->condition, "If condition is constant");
            }
            else if (auto* sw = dynamic_cast<SwitchStatement*>(node)) checkSwitch(*sw->selectorExpr, sw->cases, true);
            else if (auto* loop = dynamic_cast<EnhancedForStatement*>(node)) checkVariable(loop->variableDecl);
            else if (auto* guarded = dynamic_cast<TryStatement*>(node))
            {
                for (const auto& entry : guarded->resources)
                    if (entry.resourceDecl)
                        for (const auto& item : entry.resourceDecl->declarators)
                        {
                            const auto id = declared(item);
                            resources.insert(id);
                            if (!used.contains(id))
                                warn(W::Try, item, "Resource '" + utf8(item.name) + "' is never referenced in the try body");
                        }
                if (abrupt(guarded->finallyBlock.get()))
                    warn(W::Finally, *guarded->finallyBlock, "Finally block cannot complete normally");
                for (const auto& handler : guarded->catches)
                {
                    if (handler.body && handler.body->statements.empty())
                        warn(W::EmptyCatch, *handler.body, "Exception is silently discarded");
                    for (const auto& t : handler.exceptionTypes)
                    {
                        checkType(t);
                        if (name(type(t)) == u"java.lang.Throwable" || name(type(t)) == u"java.lang.Exception")
                            warn(W::BroadCatch, t, "Catch clause handles a broad exception type");
                    }
                }
            }
            else if (auto* sync = dynamic_cast<SynchronizedStatement*>(node))
            {
                const auto t = type(sync->monitorExpr.get());
                const auto* use = named(t);
                if (use && (primitive(t) || (api.contains(use->declaration) && api.at(use->declaration).valueBased)))
                    warn(W::Identity, *sync->monitorExpr, "Synchronization on a value-based class");
            }
            else if (auto* ret = dynamic_cast<ReturnStatement*>(node); ret && ret->value)
            {
                if (const auto* fn = sem.findExecutable(executable))
                {
                    conversion(*ret->value, fn->returnType);
                    if (fn->isVarargs && !fn->parameters.empty() && reference(ret->value.get()) == fn->parameters.back()
                        && !reifiable(sem.requireVariable(fn->parameters.back()).type))
                        warn(W::Varargs, *ret->value, "Returning a non-reifiable varargs array exposes it to callers");
                }
            }
            else if (auto* stmt = dynamic_cast<ExprStatement*>(node))
            {
                if (const auto* call = dynamic_cast<CallExpr*>(stmt->expression.get()))
                    if (const auto* symbol = sem.findSymbol(reference(call)))
                    {
                        const auto* cls = sem.findTypeSymbol(symbol->owner);
                        if (cls && cls->canonicalName == u"java.lang.String"
                            && (symbol->name == u"trim" || symbol->name == u"strip" || symbol->name == u"substring"
                            || symbol->name == u"replace" || symbol->name == u"toLowerCase" || symbol->name == u"toUpperCase"
                            || symbol->name == u"concat" || symbol->name == u"replaceAll"))
                            warn(W::IgnoredResult, *call, "Discarded result of String." + utf8(symbol->name) + "()");
                    }
            }
            const Statement* body = nullptr;
            if (auto* loop = dynamic_cast<WhileStatement*>(node)) body = loop->body.get();
            if (auto* loop = dynamic_cast<ForStatement*>(node)) body = loop->body.get();
            if (auto* loop = dynamic_cast<DoWhileStatement*>(node)) body = loop->body.get();
            if (dynamic_cast<const EmptyStatement*>(body)) warn(W::EmptyLoop, *body, "Empty loop statement");
            LoweringWalker::statement(node);
        }

        void WarningAnalysis::condition(uptr<Expr>& expr)
        {
            if (!indexing && expr && dynamic_cast<const AssignExpr*>(unparenthesizedExpr(expr.get())))
                warn(W::AssignmentCondition, *expr, "Assignment used as a condition");
            LoweringWalker::condition(expr);
        }

        void WarningAnalysis::checkBinary(const BinaryExpr& binary)
        {
            const auto* left = unparenthesizedExpr(binary.left.get());
            const auto* right = unparenthesizedExpr(binary.right.get());
            const auto a = primitive(type(left)), b = primitive(type(right));
            const auto id = reference(left);
            const bool self = id != SymbolId::Invalid && id == reference(right)
                && dynamic_cast<const NameExpr*>(left) && dynamic_cast<const NameExpr*>(right);
            const auto* assignment = dynamic_cast<const AssignExpr*>(&binary);
            const auto* math = dynamic_cast<const ArithmeticExpr*>(&binary);
            const auto* compare = dynamic_cast<const CompareExpr*>(&binary);
            if (a && b && *a <= PrimitiveType::Long && *b <= PrimitiveType::Long && integer(right) == 0
                && ((math && (math->op == ArithmeticOp::Divide || math->op == ArithmeticOp::Modulo))
                    || (assignment && (assignment->op == AssignOp::SlashAssign || assignment->op == AssignOp::PercentAssign))))
                warn(W::Divzero, *right, "Integer division or remainder by zero");
            if (assignment)
            {
                if (assignment->op == AssignOp::Assign)
                {
                    if (self) warn(W::SelfAssign, binary, "Variable is assigned to itself");
                    if (const auto* field = dynamic_cast<const MemberAccessExpr*>(left))
                    {
                        const auto* receiver = named(type(field->receiver.get()));
                        const auto* variable = sem.findVariable(id);
                        if (receiver && receiver->isRaw && variable && !has(id, FlagType::Static)
                            && !reifiable(variable->type))
                            warn(W::Unchecked, binary, "Unchecked assignment to field '" + utf8(field->name) + "' of raw type");
                    }
                    conversion(*right, type(left));
                }
                else if (a && b && *a != PrimitiveType::Boolean && *b != PrimitiveType::Boolean
                    && assignment->op != AssignOp::LeftShiftAssign && assignment->op != AssignOp::RightShiftAssign
                    && assignment->op != AssignOp::UnsignedRightShiftAssign
                    && (*a < *b || ((*a == PrimitiveType::Char || *b == PrimitiveType::Char)
                        && *a != *b && *a < PrimitiveType::Int)))
                    warn(W::LossyConversions, binary, "Compound assignment may lose precision");
            }
            if (compare)
            {
                const bool equality = compare->op == CompareOp::Equal || compare->op == CompareOp::NotEqual;
                const bool floating = (a && *a >= PrimitiveType::Float) || (b && *b >= PrimitiveType::Float);
                if (self && !floating) warn(W::SelfComparison, binary, "Variable is compared with itself");
                if (equality && floating) warn(W::FloatEquality, binary, "Exact equality comparison of floating-point values");
                if (equality && name(type(left)) == u"java.lang.String" && name(type(right)) == u"java.lang.String")
                    warn(W::StringComparison, binary, "String comparison uses reference identity instead of content");
                if (equality && (dynamic_cast<const BooleanExpr*>(left) || dynamic_cast<const BooleanExpr*>(right)))
                    warn(W::BooleanComparison, binary, "Explicit comparison with a boolean literal");
            }
            if (dynamic_cast<const ShiftExpr*>(&binary))
                if (const auto distance = integer(right); distance && (*distance < 0 || *distance >= (a == PrimitiveType::Long ? 64 : 32)))
                    warn(W::ShiftCount, *right, "Shift distance is masked to the operand width");
        }

        void WarningAnalysis::checkCall(const CallExpr& call)
        {
            const auto* binding = sem.findInvocation(call);
            const auto id = reference(&call);
            const auto* method = sem.findExecutable(id);
            if (!method || !binding) return;
            const auto& symbol = sem.requireSymbol(id);
            const auto* cls = sem.findTypeSymbol(symbol.owner);
            const auto* member = dynamic_cast<const MemberAccessExpr*>(call.callee.get());
            const auto* receiver = member ? unparenthesizedExpr(member->receiver.get()) : nullptr;
            const auto receiverType = type(receiver);
            const auto* receiverClass = named(receiverType);
            const auto* caller = sem.findExecutable(executable);
            if (has(id, FlagType::Static) && receiver && !sem.findTypeSymbol(reference(receiver)))
                warn(W::Static, call, "Access static method '" + utf8(symbol.name) + "' through its declaring type");
            if (receiver && symbol.name == u"close" && resources.contains(reference(receiver)))
                warn(W::Try, call, "Explicit close() on a resource managed by try");
            if (cls && cls->canonicalName == u"java.lang.Thread" && symbol.name == u"run")
                warn(W::ThreadRun, call, "Thread.run() executes on the current thread");
            if (symbol.name == u"equals" && call.arguments.size() == 1
                && dynamic_cast<const NullExpr*>(unparenthesizedExpr(call.arguments[0].get())))
                warn(W::EqualsNull, call, "Use a null check instead of equals(null)");
            if (std::get_if<ArrayType>(sem.findType(receiverType)))
            {
                if (symbol.name == u"equals") warn(W::ArrayEquals, call, "Array.equals compares object identity");
                if (symbol.name == u"toString") warn(W::ArrayToString, call, "Array.toString does not print array contents");
            }
            if (caller && caller->kind == ExecutableKind::Constructor && !has(owner, FlagType::Final)
                && !has(executable, FlagType::Private)
                && ((!has(id, FlagType::Static) && !has(id, FlagType::Private) && !has(id, FlagType::Final)
                    && (!member || dynamic_cast<const ThisExpr*>(receiver)))
                    || std::ranges::any_of(call.arguments, [](const auto& arg)
                        { return dynamic_cast<const ThisExpr*>(unparenthesizedExpr(arg.get())) != nullptr; })))
                warn(W::ThisEscape, call, "Constructor may expose this before initialization is complete");

            // Erasure is unsafe only for formals that depend on the raw receiver's type arguments.
            if (receiverClass && receiverClass->isRaw && !has(id, FlagType::Static))
            {
                const auto depends = [&](auto&& self, TypeId t) -> bool
                {
                    if (const auto* param = std::get_if<TypeVariable>(sem.findType(t)))
                        return sem.requireSymbol(param->declaration).owner != id;
                    if (const auto* arr = std::get_if<ArrayType>(sem.findType(t))) return self(self, arr->component);
                    if (const auto* use = named(t)) return !use->arguments.empty();
                    return false;
                };
                for (const auto param : method->parameters)
                    if (depends(depends, sem.requireVariable(param).type))
                        warn(W::Unchecked, call, "Unchecked call to '" + utf8(symbol.name) + "' on a raw receiver");
            }
            const auto& params = binding->signature.parameterTypes;
            for (size_t i = 0; i < std::min(params.size(), call.arguments.size()); ++i)
                conversion(*call.arguments[i], params[i]);
            if (binding->usesVariableArity && !params.empty() && !reifiable(params.back()))
            {
                const auto* origin = std::get_if<SourceDeclaration>(&symbol.origin);
                const auto* decl = origin ? dynamic_cast<const Decl*>(origin->node) : nullptr;
                if (decl && !annotation(modifiers(*decl), u"SafeVarargs"))
                    warn(W::Unchecked, call, "Unchecked generic array creation for a variable-arity call");
            }
        }

        void WarningAnalysis::expression(uptr<Expr>& expr)
        {
            if (!expr) return;
            if (indexing) return LoweringWalker::expression(expr);
            const auto id = reference(expr.get());
            if (id != SymbolId::Invalid) use(*expr, id);
            if (const auto* binary = dynamic_cast<const BinaryExpr*>(expr.get())) checkBinary(*binary);
            else if (const auto* call = dynamic_cast<const CallExpr*>(expr.get()))
            {
                checkCall(*call);
                for (const auto& t : call->typeArguments) checkType(t);
            }
            else if (const auto* member = dynamic_cast<const MemberAccessExpr*>(expr.get()))
            {
                const auto* receiver = unparenthesizedExpr(member->receiver.get());
                if (has(id, FlagType::Static) && sem.findVariable(id) && !sem.findTypeSymbol(reference(receiver)))
                    warn(W::Static, *expr, "Access static field '" + utf8(member->name) + "' through its declaring type");
                if (const auto* cast = dynamic_cast<const CastExpr*>(receiver)) receiver = unparenthesizedExpr(cast->value.get());
                if (dynamic_cast<const NullExpr*>(receiver) && !has(id, FlagType::Static))
                    warn(W::NullDereference, *expr, "Dereferencing null");
            }
            else if (const auto* creation = dynamic_cast<const NewExpr*>(expr.get()))
            {
                checkType(creation->type);
                for (const auto& t : creation->typeArguments) checkType(t);
            }
            else if (const auto* array = dynamic_cast<const NewArrayExpr*>(expr.get()))
            {
                checkType(array->elementType);
                for (const auto& dimension : array->dimensions)
                    if (integer(dimension.sizeExpr.get()).value_or(0) < 0)
                        warn(W::NegativeArraySize, *dimension.sizeExpr, "Negative array length");
            }
            else if (const auto* cast = dynamic_cast<const CastExpr*>(expr.get()))
            {
                checkType(cast->castType);
                const auto src = type(cast->value.get()), dest = type(cast->castType);
                const auto* value = unparenthesizedExpr(cast->value.get());
                if (dynamic_cast<const LambdaExpr*>(value) || dynamic_cast<const MethodRefExpr*>(value))
                    return LoweringWalker::expression(expr);
                if (same(src, dest) && cast->additionalBounds.empty())
                    warn(W::Cast, *expr, "Redundant cast to the expression's own type");
                else if (losesTypeArguments(src, dest))
                    warn(W::Unchecked, *expr, "Unchecked cast to a non-reifiable type");
            }
            else if (const auto* selection = dynamic_cast<const SwitchExpr*>(expr.get()))
                checkSwitch(*selection->selectorExpr, selection->cases, false);
            else if (const auto* check = dynamic_cast<const InstanceOfExpr*>(expr.get()))
            {
                if (check->testType) checkType(*check->testType);
            }
            else if (const auto* literal = dynamic_cast<const ClassLiteralExpr*>(expr.get()))
            {
                if (const auto* cls = named(type(literal->type))) use(literal->type, cls->declaration);
            }
            else if (const auto* cond = dynamic_cast<const ConditionalExpr*>(expr.get()))
            {
                if (std::get_if<jboolean>(constant(cond->condition.get())))
                    warn(W::ConstantCondition, *cond->condition, "Conditional expression has a constant condition");
                if (dynamic_cast<const ConditionalExpr*>(unparenthesizedExpr(cond->whenTrue.get()))
                    || dynamic_cast<const ConditionalExpr*>(unparenthesizedExpr(cond->whenFalse.get())))
                    warn(W::NestedConditional, *expr, "Nested conditional expression");
            }
            else if (const auto* text = dynamic_cast<const StringExpr*>(expr.get());
                text && text->textBlock && text->range && enabled(W::TextBlocks))
            {
                const auto begin = text->range->begin.offsetInFile;
                const auto raw = source.substr(begin, text->range->end.offsetInFile - begin);
                // Tabs and spaces can occupy the same character position but render differently.
                ustr_view indent;
                for (auto pos = raw.find_first_of(u"\r\n"); pos != raw.npos;)
                {
                    const auto start = raw.find_first_not_of(u"\r\n", pos);
                    if (start == raw.npos) break;
                    pos = raw.find_first_of(u"\r\n", start);
                    const auto line = raw.substr(start, pos - start);
                    const auto width = line.find_first_not_of(u" \t\f");
                    if (width == line.npos || !width) continue;
                    const auto prefix = line.substr(0, width);
                    const auto common = std::min(prefix.size(), indent.size());
                    if (prefix.substr(0, common) != indent.substr(0, common))
                        warn(W::TextBlocks, *text, "Inconsistent indentation in a text block");
                    if (width > indent.size()) indent = prefix;
                }
                if (raw.find(u" \n") != ustr_view::npos || raw.find(u"\t\n") != ustr_view::npos
                    || raw.find(u" \r") != ustr_view::npos || raw.find(u"\t\r") != ustr_view::npos)
                    warn(W::TextBlocks, *text, "Trailing whitespace in a text block will be stripped");
            }
            LoweringWalker::expression(expr);
        }

        void WarningAnalysis::checkImports()
        {
            std::set<std::pair<ImportType, ustr>> seen;
            const auto* pkg = sem.findPackage(unit->package);
            for (const auto& entry : unit->tree->importDecls)
            {
                const auto split = entry.name.rfind(u'.');
                const auto prefix = entry.name.substr(0, split);
                if (!seen.emplace(entry.importType, entry.name).second ||
                    (entry.importType == ImportType::Type && (prefix == u"java.lang" || (pkg && prefix == pkg->qualifiedName))))
                {
                    warn(W::RedundantImport, entry, "Redundant import of '" + utf8(entry.name) + "'");
                    continue;
                }
                if (entry.importType != ImportType::Type || !enabled(W::UnusedImport)) continue;
                const auto found = sem.classes.find(entry.name);
                if (found != sem.classes.end() && !fileUses.contains(found->second))
                    warn(W::UnusedImport, entry, "Unused import of '" + utf8(entry.name) + "'");
            }
        }

        void WarningAnalysis::checkModule(const ModuleDecl& module)
        {
            const auto* info = sem.findModule(unit->module);
            if (!info) return;
            for (size_t i = 0; i < module.name.size(); ++i)
                if ((i + 1 == module.name.size() || module.name[i + 1] == u'.')
                    && module.name[i] >= u'0' && module.name[i] <= u'9')
                    warn(W::Module, module, "Module name component ends in a digit");
            for (const auto& directive : module.directives)
            {
                if (directive.directiveType == ModuleDirectiveType::Requires)
                {
                    if (directive.name.starts_with(u"jdk.incubator."))
                        warn(W::Incubating, directive, "Use of incubating module '" + utf8(directive.name) + "'");
                    for (const auto& link : info->requiresModules)
                        if (sem.requireSymbol(link.module).name == directive.name && sem.requireModule(link.module).automatic)
                            warn(link.isTransitive ? W::RequiresTransitiveAutomatic : W::RequiresAutomatic,
                                directive, "Dependency on automatic module '" + utf8(directive.name) + "'");
                }
                if (directive.directiveType == ModuleDirectiveType::Opens &&
                    std::ranges::none_of(sem.sourceUnits, [&](const auto& item)
                    {
                        const auto* p = sem.findPackage(item.second.package);
                        return p && item.second.module == unit->module && p->qualifiedName == directive.name;
                    }))
                    warn(W::Opens, directive, "No input classes in opened package '" + utf8(directive.name) + "'");
            }
        }

        void WarningAnalysis::checkOptions()
        {
            if (!config.useReleasePlatform && config.sourceLangLevel != config.targetLangLevel)
                report(W::Options, "Source and target levels differ. Use --release to constrain the platform API");
            const std::string service = "META-INF/services/javax.annotation.processing.Processor";
            for (const auto* paths : {&config.classPaths, &config.modulePaths})
                for (const auto& path : *paths)
                {
                    std::error_code error;
                    const bool directory = fs::is_directory(path.fsPath(), error);
                    if (!directory && !fs::is_regular_file(path.fsPath(), error))
                    {
                        report(W::Path, "Search path entry does not exist: " + path.string());
                        continue;
                    }
                    if (!enabled(W::Processing) && !enabled(W::Path)) continue;
                    try
                    {
                        if (directory)
                        {
                            if (!fs::is_regular_file(path.fsPath() / service, error)) continue;
                        }
                        else
                        {
                            if (path.fsPath().extension() == ".jmod") continue;
                            ZipArchive zip(path);
                            if (!jcutils::contains(zip.entries(), service)) continue;
                        }
                        report(W::Processing, "Processor service in " + path.string() + " will not run in cppjavac");
                    }
                    catch (const std::exception&)
                    {
                        report(W::Path, "Cannot read search path archive: " + path.string());
                    }
                }
        }

        void WarningAnalysis::run()
        {
            if (std::ranges::none_of(warningList, [&](const auto& w) { return enabled(w.id); })) return;
            checkOptions();
            for (const auto& [site, id] : sem.references) used.insert(id);
            for (const auto& [site, call] : sem.invocations)
                if (const auto* id = std::get_if<SymbolId>(&call.target)) used.insert(*id);

            // Index API declarations in every file before inspecting any use sites.
            // Keep source order deterministic even when semantic tables are hashed.
            std::map<Path, const SourceUnit*> files;
            for (const auto& [id, item] : sem.sourceUnits) files.emplace(item.file, &item);
            for (const bool first : {true, false})
            {
                indexing = first;
                for (const auto& [path, item] : files)
                {
                    unit = item;
                    source = data.sourceCodes.at(path);
                    fileUses.clear();
                    reported.clear();
                    auto& tree = data.parserResults.at(path).compilationUnit;
                    if (!first && tree.moduleDecl) checkModule(*tree.moduleDecl);
                    walk(tree);
                    if (!first) checkImports();
                    std::ranges::stable_sort(pending, {}, [](const Diagnostic& d) { return d.range->begin.offsetInFile; });
                    for (auto& d : pending) report(d.kind, std::move(d.text), d.range);
                    pending.clear();
                }
            }
        }
    }

    void checkWarnings(const JavacConfig& config, CompileRtData& data, ApiMetadata metadata)
    {
        WarningAnalysis(config, data, std::move(metadata)).run();
    }
}
