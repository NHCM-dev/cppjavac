//
// Created by NHCM on 2026/12/13.
//

#ifndef CPPJAVAC_BYTECODEASSEMBLER_H
#define CPPJAVAC_BYTECODEASSEMBLER_H
#include <exception>
#include <functional>
#include <map>
#include <set>

#include "ClassFileGenerator.h"
#include "main/core/DataDef.h"
#include "main/core/def/Optimization.h"
#include "../../semantic/semanticdefs/SymbolicAST.h"

namespace javac::bc
{
    class InstAssembler;

    enum class TypeAnnotationKind : uint8_t
    {
        ClassParameter = 0x00,
        MethodParameter = 0x01,
        Supertype = 0x10,
        ClassParameterBound = 0x11,
        MethodParameterBound = 0x12,
        Field = 0x13,
        Return = 0x14,
        Receiver = 0x15,
        FormalParameter = 0x16,
        Throws = 0x17,
        Local = 0x40,
        Resource = 0x41,
        Catch = 0x42,
        InstanceOf = 0x43,
        New = 0x44,
        ConstructorReference = 0x45,
        MethodReference = 0x46,
        Cast = 0x47,
        ConstructorTypeArgument = 0x48,
        MethodTypeArgument = 0x49,
        ConstructorReferenceTypeArgument = 0x4a,
        MethodReferenceTypeArgument = 0x4b
    };

    struct TypeAnnotationRange
    {
        uint16_t startPc;
        uint16_t length;
        uint16_t slot;
        auto operator<=>(const TypeAnnotationRange&) const = default;
    };

    struct TypeAnnotationTarget
    {
        TypeAnnotationKind kind;
        uint16_t index = 0;
        uint8_t argument = 0;
        std::vector<TypeAnnotationRange> ranges;
        auto operator<=>(const TypeAnnotationTarget&) const = default;
    };

    struct TypeAnnotationEntry
    {
        TypeAnnotationTarget target;
        symbolic::TypePath path;
        const symbolic::Annotation* annotation;
    };

    class BCAssembler
    {
        friend class InstAssembler;

        const LangLevel targetLevel;
        const symbolic::SymbolicAST& ast;
        const std::set<DebugInfo> debugInfo;
        const std::set<JavacOptimization> optimizations;
        std::map<ustr, const symbolic::Symbol*, std::less<>> classes;

        std::map<Path, ClassFile> results;


        [[nodiscard]] const symbolic::Symbol& requireSymbol(semantic::SymbolId id) const;
        [[nodiscard]] const semantic::TypeRecord& requireType(semantic::TypeId id) const;
        [[nodiscard]] const semantic::TypeSymbol& requireTypeSymbol(semantic::SymbolId id) const;
        [[nodiscard]] const semantic::VariableSymbol& requireVariable(semantic::SymbolId id) const;
        [[nodiscard]] static const symbolic::Expr& unparenthesized(const symbolic::Expr& node);
        [[nodiscard]] static const symbolic::Invocation& requireInvocation(const symbolic::Invocable& node);
        [[nodiscard]] bool isVoid(semantic::TypeId type) const;

        [[nodiscard]] opt<semantic::TypeId> eraseTypeVariable(semantic::TypeId type) const;
        [[nodiscard]] ustr getClassName(semantic::TypeId type) const;
        [[nodiscard]] ustr getSignature(semantic::TypeId type) const;
        [[nodiscard]] ustr getTypeParametersSignature(std::span<const semantic::SymbolId> parameters) const;
        void addExecutableSignature(const semantic::ExecutableSymbol& executable, ClassFileGenerator& generator,
            std::vector<AttributeInfo>& attributes) const;
        void writeAnnotationValue(HexGenerator& bytes, const symbolic::Expr& expression, semantic::TypeId expected,
            ClassFileGenerator& generator) const;
        void writeAnnotation(HexGenerator& bytes, const symbolic::Annotation& annotation,
            ClassFileGenerator& generator) const;
        void writeAnnotationGroup(HexGenerator& bytes, std::span<const symbolic::Annotation* const> group,
            ClassFileGenerator& generator) const;
        [[nodiscard]] semantic::AnnotationRetention annotationGroupRetention(
            std::span<const symbolic::Annotation* const> group) const;
        void writeAnnotations(HexGenerator& bytes, std::span<const symbolic::Annotation* const> annotations,
            semantic::AnnotationRetention visibility, ClassFileGenerator& generator) const;
        void addAnnotations(std::span<const symbolic::Annotation* const> annotations, ClassFileGenerator& generator,
            std::vector<AttributeInfo>& attributes) const;
        void addParameterAnnotations(const symbolic::ExecutableDecl& executable, ClassFileGenerator& generator,
            std::vector<AttributeInfo>& attributes) const;
        [[nodiscard]] bool canAnnotate(const symbolic::Annotation& annotation, ustr_view target) const;
        std::vector<const symbolic::Annotation*> getAnnotations(
            std::span<const uptr<symbolic::ModifierFlag>> modifiers, ustr_view target) const;
        void collectTypeAnnotations(std::vector<TypeAnnotationEntry>& entries, const TypeAnnotationTarget& target,
            const symbolic::TypeNode* type, std::span<const uptr<symbolic::ArrayDimension>> dimensions = {},
            std::span<const uptr<symbolic::ModifierFlag>> modifiers = {},
            const symbolic::ArrayDimension* varargs = nullptr) const;
        void addTypeAnnotations(const std::vector<TypeAnnotationEntry>& entries, ClassFileGenerator& generator,
            std::vector<AttributeInfo>& attributes) const;
        void collectTypeParameters(std::vector<TypeAnnotationEntry>& entries,
            std::span<const uptr<symbolic::GenericParameter>> parameters, bool method) const;
        void addExecutableTypeAnnotations(const symbolic::ExecutableDecl& declaration,
            ClassFileGenerator& generator, std::vector<AttributeInfo>& attributes) const;
        [[nodiscard]] opt<AttributeInfo> makeExceptionsAttribute(const semantic::ExecutableSymbol& executable,
            ClassFileGenerator& generator) const;

        AttributeInfo generateCodes(const symbolic::BlockStatement& body, const symbolic::Symbol& symbol,
            ClassFileGenerator& generator);
        void processField(const symbolic::FieldDecl& field, ClassFileGenerator& generator);
        void processMethod(const symbolic::MethodDecl& method, ClassFileGenerator& generator);
        void processConstructor(const symbolic::ConstructorDecl& constructor, ClassFileGenerator& generator);
        void processInitializer(const symbolic::InitializerDecl& initializer, ClassFileGenerator& generator);
        void processType(const symbolic::TypeDecl& typeDecl, const Path& file, const Path& directory);
        void processModule(const symbolic::ModuleDecl& module, const Path& file, const Path& directory);
        void processCompilationUnit(const symbolic::CompilationUnit& compilationUnit, const Path& file,
            const Path& directory);
    public:
        [[nodiscard]] static ustr internalClassName(const semantic::TypeSymbol& type);
        [[nodiscard]] bool isAssignableClass(ustr_view source, ustr_view target) const;
        [[nodiscard]] ustr getDescriptor(semantic::TypeId type) const;
        // Uses the declared formal parameters. Lowering adds any synthetic parameters.
        [[nodiscard]] ustr getDescriptor(const semantic::ExecutableSymbol& executable) const;

        explicit BCAssembler(const symbolic::SymbolicAST& ast, opt<LangLevel> target = std::nullopt,
            std::set<DebugInfo> debug = {}, std::set<JavacOptimization> optimizations = DefaultOptimization);

        std::map<Path, ClassFile> assemble(
            const std::function<void(const Path&, const std::exception&)>& reportError = {});
    };
} // javac

#endif //CPPJAVAC_BYTECODEASSEMBLER_H
