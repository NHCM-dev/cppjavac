//
// Created by NHCM on 2026/11/28.
//

#ifndef CPPJAVAC_TYPESDEF_H
#define CPPJAVAC_TYPESDEF_H

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "SemanticIds.h"
#include "main/core/def/JavaDef.h"

namespace javac::semantic
{
    // Type assigned to a malformed or unresolved expression to retain its semantic result.
    struct ErrorType {};
    // The type of the null literal.
    struct NullType {};
    // The result of a method declared with void.
    struct VoidType {};

    // One of Java's eight primitive types.
    struct PrimitiveValueType
    {
        PrimitiveType type{};
    };

    // A type introduced by a class or interface declaration, such as String or Map<K, V>.
    struct DeclaredType
    {
        SymbolId declaration{}; // The declared type shared by all its parameterizations.
        std::optional<TypeId> enclosingType; // Enclosing type, as in Outer<T>.Inner<U>.
        std::vector<TypeId> typeArguments; // Actual type arguments in declaration order; empty for a raw use.
        bool isRaw = false; // True for a raw use of a generic declaration.
    };

    // One array type. The component of int[][] is int[].
    struct ArrayType
    {
        TypeId componentType{};
    };

    // A reference to a declared type parameter, such as T.
    struct TypeVariableType
    {
        SymbolId parameter{};
    };

    enum class WildcardBoundKind : std::uint8_t
    {
        Unbounded, // ?
        Extends, // ? extends Number
        Super // ? super Integer
    };

    // A wildcard argument at a use site, such as the ? in List<?>.
    struct WildcardType
    {
        WildcardBoundKind boundKind = WildcardBoundKind::Unbounded;
        std::optional<TypeId> bound; // Present for extends and super.
    };

    // A fresh type variable introduced by capture conversion.
    struct CapturedType
    {
        TypeId wildcard{};
        TypeId upperBound{};
        TypeId lowerBound{}; // May be the null type.
    };

    // An intersection of reference types, such as Runnable & Serializable.
    struct IntersectionType
    {
        std::vector<TypeId> bounds;
    };

    using SemanticType = std::variant<ErrorType, NullType, VoidType, PrimitiveValueType, DeclaredType,
        ArrayType, TypeVariableType, WildcardType, CapturedType, IntersectionType>;

    // The types of a method or constructor, including a type after substitution at a use site.
    struct ExecutableType
    {
        std::vector<TypeId> parameterTypes; // Formal parameter types in order; a varargs parameter has array type.
        std::optional<TypeId> returnType; // Absent for a constructor; VoidType for a void method.
        std::vector<TypeId> thrownTypes;
    };

    // The value of a Java constant expression.
    using ConstantValue = std::variant<jboolean, jbyte, jshort, jchar, jint, jlong, jfloat, jdouble, std::u16string>;
} // javac::semantic

#endif //CPPJAVAC_TYPESDEF_H
