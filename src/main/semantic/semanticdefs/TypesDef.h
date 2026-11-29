//
// Created by NHCM on 2026/11/29.
//

#ifndef CPPJAVAC_TYPESDEF_H
#define CPPJAVAC_TYPESDEF_H

#include <cstdint>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

#include "main/core/def/JavaDef.h"

namespace javac::semantic
{
    // Keys into the corresponding tables of one semantic result. Zero means no entry.
    enum class SymbolId : std::uint32_t { Invalid };
    enum class TypeId : std::uint32_t { Invalid };
    enum class ScopeId : std::uint32_t { Invalid };
    enum class SourceUnitId : std::uint32_t { Invalid };

    enum class SpecialType : std::uint8_t
    {
        Error, // A type that failed analysis; an unresolved slot still uses TypeId::Invalid.
        Null, // The type of the null literal.
        Void // The return type of a void method.
    };

    // One use of a class or interface, such as String, List<String> or Outer<T>.Inner<U>.
    struct DeclaredType
    {
        SymbolId declaration = SymbolId::Invalid; // Shared by all uses of the same declaration.
        TypeId enclosingType = TypeId::Invalid; // Enclosing type for an inner class use.
        std::vector<TypeId> arguments;
        bool isRaw = false; // True for a raw use; arguments is then empty.
    };

    // One dimension of an array. The component of int[][] is int[].
    struct ArrayType
    {
        TypeId component = TypeId::Invalid;
    };

    // A use of a declared type parameter, such as T.
    struct TypeVariable
    {
        SymbolId declaration = SymbolId::Invalid;
    };

    enum class WildcardKind : std::uint8_t
    {
        Unbounded,
        Extends,
        Super
    };

    // A wildcard used as a type argument: ?, ? extends Number or ? super Integer.
    struct WildcardType
    {
        WildcardKind kind = WildcardKind::Unbounded;
        TypeId bound = TypeId::Invalid; // Present for extends and super.
    };

    // One fresh variable produced by capture conversion, with its own TypeId.
    struct CapturedType
    {
        TypeId wildcard = TypeId::Invalid;
        TypeId upperBound = TypeId::Invalid;
        TypeId lowerBound = TypeId::Invalid; // May be the null type.
    };

    // Several bounds on the same type, such as Runnable & Serializable.
    struct IntersectionType
    {
        std::vector<TypeId> bounds;
    };

    using TypeRecord = std::variant<SpecialType, PrimitiveType, DeclaredType, ArrayType, TypeVariable,
        WildcardType, CapturedType, IntersectionType>;
    using TypeTable = std::unordered_map<TypeId, TypeRecord>;

    // Parameter and result types of a method, constructor or function descriptor.
    struct ExecutableSignature
    {
        std::vector<TypeId> parameterTypes; // A variable-arity parameter has array type here.
        TypeId returnType = TypeId::Invalid; // Constructors have no return type; void methods use SpecialType::Void.
        std::vector<TypeId> thrownTypes;
    };

    // The value of a Java constant expression.
    using ConstantValue = std::variant<jboolean, jbyte, jshort, jchar, jint, jlong, jfloat, jdouble, std::u16string>;
} // javac::semantic

#endif //CPPJAVAC_TYPESDEF_H
