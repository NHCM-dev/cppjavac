//
// Created by NHCM on 2026/12/24.
//

#include "HeaderFilesGenerator.h"

#include <algorithm>
#include <format>
#include <stdexcept>

#include "JniDefs.h"
#include "main/bytecode/assembler/BCAssembler.h"
#include "main/tool/EncodingTool.h"
#include "main/tool/compiler/JavaSourceRenderTool.h"
#include "main/util/DataUtil.h"

namespace javac
{
    namespace
    {
        std::string escapeName(ustr_view name)
        {
            std::string result;
            for (const auto ch : name)
            {
                if ((ch >= u'A' && ch <= u'Z') || (ch >= u'a' && ch <= u'z') || (ch >= u'0' && ch <= u'9'))
                {
                    if (ch >= u'0' && ch <= u'3' && (result.empty() || result.back() == '_'))
                        throw std::runtime_error("Name cannot be escaped for JNI: " + EncodingTool::utf16ToUtf8(name));
                    result += static_cast<char>(ch);
                }
                else if (ch == u'/')
                    result += '_';
                else if (ch == u'_')
                    result += jni::ESCAPED_UNDERSCORE;
                else if (ch == u';')
                    result += jni::ESCAPED_SEMICOLON;
                else if (ch == u'[')
                    result += jni::ESCAPED_BRACKET;
                else
                    result += std::format(jni::ESCAPED_UNIT, static_cast<unsigned>(ch));
            }
            return result;
        }

        std::string_view nativeType(ustr_view descriptor, const bc::BCAssembler& assembler)
        {
            if (descriptor == u"V")
                return jni::VOID;
            for (const auto& primitive : jni::PRIMITIVES)
            {
                if (descriptor.size() == 1 && descriptor.front() == primitive.descriptor)
                    return primitive.scalar;
                if (descriptor.size() == 2 && descriptor.front() == u'[' && descriptor.back() == primitive.descriptor)
                    return primitive.array;
            }
            if (descriptor.starts_with(u'['))
                return jni::OBJECT_ARRAY;

            const auto className = descriptor.substr(1, descriptor.size() - 2);
            if (className == jni::STRING_CLASS)
                return jni::STRING;
            if (className == jni::CLASS_CLASS)
                return jni::CLASS;
            if (assembler.isAssignableClass(className, jni::THROWABLE_CLASS))
                return jni::THROWABLE;
            return jni::OBJECT;
        }

        struct NativeClass
        {
            const symbolic::TypeDecl* declaration;
            std::vector<const symbolic::MethodDecl*> methods;
        };
    }

    HeaderFilesGenerator::HeaderFilesGenerator(const Path& outputDir, const symbolic::SymbolicAST& ast)
        : outputDir(outputDir), ast(ast)
    {}

    std::map<Path, ByteArray> HeaderFilesGenerator::generate(const bc::BCAssembler& assembler) const
    {
        std::vector<NativeClass> classes;
        std::vector<const symbolic::MethodDecl*> methods;
        const auto visit = [&](auto&& self, const std::vector<uptr<symbolic::Decl>>& declarations) -> void
        {
            for (const auto& declaration : declarations)
            {
                const auto* type = dynamic_cast<const symbolic::TypeDecl*>(declaration.get());
                if (!type)
                    continue;
                NativeClass nativeClass{.declaration = type};
                for (const auto& member : type->members)
                {
                    const auto* method = dynamic_cast<const symbolic::MethodDecl*>(member.get());
                    if (method && jcutils::contains(method->symbol->modifiers, FlagType::Native))
                    {
                        nativeClass.methods.push_back(method);
                        methods.push_back(method);
                    }
                }
                if (!nativeClass.methods.empty())
                    classes.push_back(smove(nativeClass));
                self(self, type->members);
            }
        };
        for (const auto& [path, unit] : ast.units)
        {
            visit(visit, unit.decls);
        }

        std::map<Path, ByteArray> result;
        if (methods.empty())
        {
            return result;
        }
        const auto declarations = JavaSourceRenderTool::renderMethodDeclarations(ast, methods);
        for (const auto& [declaration, nativeMethods] : classes)
        {
            const auto& type = std::get<semantic::TypeSymbol>(declaration->symbol->data);
            const auto binaryName = EncodingTool::utf16ToUtf8(type.binaryName);
            const auto escapedClass = escapeName(bc::BCAssembler::internalClassName(type));
            auto fileStem = binaryName;
            std::ranges::replace(fileStem, '.', '_');
            std::ranges::replace(fileStem, '$', '_');
            const auto path = outputDir / Path(std::format(jni::OUTPUT_NAME, fileStem));

            std::string text(jni::GENERATED);
            text += std::format(jni::HEADER_FOR, binaryName);
            text += std::format(jni::GUARD_BEGIN, escapedClass);
            text += jni::INCLUDE;
            text += jni::LINKAGE_BEGIN;

            std::map<ustr, std::size_t> overloads;
            for (const auto* method : nativeMethods)
                ++overloads[method->symbol->name];

            for (const auto* method : nativeMethods)
            {
                const auto& symbol = *method->symbol;
                const auto& executable = std::get<semantic::ExecutableSymbol>(symbol.data);
                const auto signature = assembler.getDescriptor(executable);
                auto name = std::format(jni::FUNCTION_NAME, escapedClass, escapeName(symbol.name));
                if (overloads.at(symbol.name) > 1)
                {
                    const auto parameters = ustr_view(signature).substr(1, signature.find(u')') - 1);
                    name += std::format(jni::OVERLOAD_SUFFIX, escapeName(parameters));
                }
                std::string arguments(jni::ENVIRONMENT);
                arguments += jni::ARGUMENT_SEPARATOR;
                arguments += jcutils::contains(symbol.modifiers, FlagType::Static) ? jni::CLASS : jni::OBJECT;
                for (const auto parameter : executable.parameters)
                {
                    const auto& variable = std::get<semantic::VariableSymbol>(ast.symbols.at(parameter).data);
                    arguments += jni::ARGUMENT_SEPARATOR;
                    arguments += nativeType(assembler.getDescriptor(variable.type), assembler);
                }

                text += std::format(jni::METHOD_COMMENT, binaryName, declarations.at(method),
                    EncodingTool::utf16ToUtf8(signature));
                text += std::format(jni::PROTOTYPE, nativeType(assembler.getDescriptor(executable.returnType), assembler),
                    name, arguments);
            }
            text += jni::HEADER_END;

            const auto* bytes = reinterpret_cast<const std::byte*>(text.data());
            if (!result.try_emplace(path, bytes, bytes + text.size()).second)
                throw std::runtime_error("Duplicate JNI header output: " + path.string());
        }
        return result;
    }
} // javac
