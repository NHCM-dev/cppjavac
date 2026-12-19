#ifndef CPPJAVAC_RENDERASTNAMES_H
#define CPPJAVAC_RENDERASTNAMES_H

#include "main/ast/astdefs/Expressions.h"

namespace javac::render
{
    using namespace ast;

    inline std::string_view enumName(FlagType value)
    {
        switch (value)
        {
            case FlagType::Public: return "public";
            case FlagType::Protected: return "protected";
            case FlagType::Private: return "private";
            case FlagType::Abstract: return "abstract";
            case FlagType::Static: return "static";
            case FlagType::Final: return "final";
            case FlagType::Transient: return "transient";
            case FlagType::Volatile: return "volatile";
            case FlagType::Synchronized: return "synchronized";
            case FlagType::Native: return "native";
            case FlagType::Strictfp: return "strictfp";
            case FlagType::Default: return "default";
            case FlagType::Sealed: return "sealed";
            case FlagType::NonSealed: return "non-sealed";
        }
        return "<unknown>";
    }

    inline std::string_view enumName(GenericType value)
    {
        switch (value)
        {
            case GenericType::Exact: return "Exact";
            case GenericType::Unbounded: return "Unbounded";
            case GenericType::Extends: return "Extends";
            case GenericType::Super: return "Super";
        }
        return "<unknown>";
    }

    inline std::string_view enumName(ObjectType value)
    {
        switch (value)
        {
            case ObjectType::Void: return "Void";
            case ObjectType::Primitive: return "Primitive";
            case ObjectType::Class: return "Class";
            case ObjectType::Array: return "Array";
            case ObjectType::GenericClass: return "GenericClass";
            case ObjectType::Inferred: return "Inferred";
        }
        return "<unknown>";
    }

    inline std::string_view enumName(PrimitiveType value)
    {
        switch (value)
        {
            case PrimitiveType::Boolean: return "boolean";
            case PrimitiveType::Byte: return "byte";
            case PrimitiveType::Short: return "short";
            case PrimitiveType::Char: return "char";
            case PrimitiveType::Int: return "int";
            case PrimitiveType::Long: return "long";
            case PrimitiveType::Float: return "float";
            case PrimitiveType::Double: return "double";
        }
        return "<unknown>";
    }

    inline std::string_view enumName(ImportType value)
    {
        switch (value)
        {
            case ImportType::Type: return "Type";
            case ImportType::TypeOnDemand: return "TypeOnDemand";
            case ImportType::Static: return "Static";
            case ImportType::StaticOnDemand: return "StaticOnDemand";
            case ImportType::Module: return "Module";
        }
        return "<unknown>";
    }

    inline std::string_view enumName(ModuleDirectiveType value)
    {
        switch (value)
        {
            case ModuleDirectiveType::Requires: return "Requires";
            case ModuleDirectiveType::Exports: return "Exports";
            case ModuleDirectiveType::Opens: return "Opens";
            case ModuleDirectiveType::Uses: return "Uses";
            case ModuleDirectiveType::Provides: return "Provides";
        }
        return "<unknown>";
    }

    inline std::string_view enumName(CompilationUnitType value)
    {
        switch (value)
        {
            case CompilationUnitType::Ordinary: return "Ordinary";
            case CompilationUnitType::Modular: return "Modular";
            case CompilationUnitType::Compact: return "Compact";
        }
        return "<unknown>";
    }

    inline std::string_view enumName(ArithmeticOp value)
    {
        switch (value)
        {
            case ArithmeticOp::Add: return "+";
            case ArithmeticOp::Minus: return "-";
            case ArithmeticOp::Multiply: return "*";
            case ArithmeticOp::Divide: return "/";
            case ArithmeticOp::Modulo: return "%";
        }
        return "<unknown>";
    }

    inline std::string_view enumName(IncDecOp value)
    {
        switch (value)
        {
            case IncDecOp::PlusPlus: return "++";
            case IncDecOp::MinusMinus: return "--";
        }
        return "<unknown>";
    }

    inline std::string_view enumName(AssignOp value)
    {
        switch (value)
        {
            case AssignOp::Assign: return "=";
            case AssignOp::PlusAssign: return "+=";
            case AssignOp::MinusAssign: return "-=";
            case AssignOp::StarAssign: return "*=";
            case AssignOp::SlashAssign: return "/=";
            case AssignOp::PercentAssign: return "%=";
            case AssignOp::AmpersandAssign: return "&=";
            case AssignOp::PipeAssign: return "|=";
            case AssignOp::CaretAssign: return "^=";
            case AssignOp::LeftShiftAssign: return "<<=";
            case AssignOp::RightShiftAssign: return ">>=";
            case AssignOp::UnsignedRightShiftAssign: return ">>>=";
        }
        return "<unknown>";
    }

    inline std::string_view enumName(CompareOp value)
    {
        switch (value)
        {
            case CompareOp::Equal: return "==";
            case CompareOp::NotEqual: return "!=";
            case CompareOp::Less: return "<";
            case CompareOp::LessEqual: return "<=";
            case CompareOp::Greater: return ">";
            case CompareOp::GreaterEqual: return ">=";
        }
        return "<unknown>";
    }

    inline std::string_view enumName(LogicalOp value)
    {
        switch (value)
        {
            case LogicalOp::And: return "&&";
            case LogicalOp::Or: return "||";
        }
        return "<unknown>";
    }

    inline std::string_view enumName(BitwiseOp value)
    {
        switch (value)
        {
            case BitwiseOp::And: return "&";
            case BitwiseOp::Or: return "|";
            case BitwiseOp::Xor: return "^";
        }
        return "<unknown>";
    }

    inline std::string_view enumName(ShiftOp value)
    {
        switch (value)
        {
            case ShiftOp::Left: return "<<";
            case ShiftOp::Right: return ">>";
            case ShiftOp::UnsignedRight: return ">>>";
        }
        return "<unknown>";
    }

    inline std::string_view enumName(UnaryOp value)
    {
        switch (value)
        {
            case UnaryOp::Plus: return "+";
            case UnaryOp::Minus: return "-";
            case UnaryOp::Not: return "!";
            case UnaryOp::Complement: return "~";
        }

        return "<unknown>";
    }

    inline std::string_view enumName(ConversionKind value)
    {
        switch (value)
        {
            case ConversionKind::Primitive: return "primitive";
            case ConversionKind::Box: return "box";
            case ConversionKind::Unbox: return "unbox";
            case ConversionKind::CheckCast: return "checkcast";
            case ConversionKind::RequireNonNull: return "require non-null";
        }
        return "<unknown>";
    }
}

#endif // CPPJAVAC_RENDERASTNAMES_H
