#include "ClassFileRenderTool.h"

#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>

#include "RenderText.h"

namespace
{
    using namespace javac::bc;

    std::string_view flagName(ClassAccessFlag flag)
    {
        switch (flag)
        {
            case ClassAccessFlag::PUBLIC: return "ACC_PUBLIC";
            case ClassAccessFlag::FINAL: return "ACC_FINAL";
            case ClassAccessFlag::SUPER: return "ACC_SUPER";
            case ClassAccessFlag::INTERFACE: return "ACC_INTERFACE";
            case ClassAccessFlag::ABSTRACT: return "ACC_ABSTRACT";
            case ClassAccessFlag::SYNTHETIC: return "ACC_SYNTHETIC";
            case ClassAccessFlag::ANNOTATION: return "ACC_ANNOTATION";
            case ClassAccessFlag::ENUM: return "ACC_ENUM";
            case ClassAccessFlag::MODULE: return "ACC_MODULE";
        }
        return {};
    }

    std::string_view flagName(FieldAccessFlag flag)
    {
        switch (flag)
        {
            case FieldAccessFlag::PUBLIC: return "ACC_PUBLIC";
            case FieldAccessFlag::PRIVATE: return "ACC_PRIVATE";
            case FieldAccessFlag::PROTECTED: return "ACC_PROTECTED";
            case FieldAccessFlag::STATIC: return "ACC_STATIC";
            case FieldAccessFlag::FINAL: return "ACC_FINAL";
            case FieldAccessFlag::VOLATILE: return "ACC_VOLATILE";
            case FieldAccessFlag::TRANSIENT: return "ACC_TRANSIENT";
            case FieldAccessFlag::SYNTHETIC: return "ACC_SYNTHETIC";
            case FieldAccessFlag::ENUM: return "ACC_ENUM";
        }
        return {};
    }

    std::string_view flagName(MethodAccessFlag flag)
    {
        switch (flag)
        {
            case MethodAccessFlag::PUBLIC: return "ACC_PUBLIC";
            case MethodAccessFlag::PRIVATE: return "ACC_PRIVATE";
            case MethodAccessFlag::PROTECTED: return "ACC_PROTECTED";
            case MethodAccessFlag::STATIC: return "ACC_STATIC";
            case MethodAccessFlag::FINAL: return "ACC_FINAL";
            case MethodAccessFlag::SYNCHRONIZED: return "ACC_SYNCHRONIZED";
            case MethodAccessFlag::BRIDGE: return "ACC_BRIDGE";
            case MethodAccessFlag::VARARGS: return "ACC_VARARGS";
            case MethodAccessFlag::NATIVE: return "ACC_NATIVE";
            case MethodAccessFlag::ABSTRACT: return "ACC_ABSTRACT";
            case MethodAccessFlag::STRICT: return "ACC_STRICT";
            case MethodAccessFlag::SYNTHETIC: return "ACC_SYNTHETIC";
        }
        return {};
    }

    template<typename Flag>
    void renderFlags(std::ostream& out, uint16_t mask, const std::vector<Flag>& flags)
    {
        out << "0x" << std::hex << std::uppercase << std::setfill('0') << std::setw(4)
            << mask << std::dec << std::nouppercase << std::setfill(' ');
        for (const auto flag : flags)
        {
            out << ' ' << flagName(flag);
        }
    }

    void renderConstant(std::ostream& out, const ConstantPoolObj& constant)
    {
        switch (constant.tag)
        {
            case ConstantPoolTag::Utf8:
            {
                const auto& entry = static_cast<const Utf8ConstantPoolObj&>(constant);
                out << "Utf8 " << javac::render::quoteUtf16(entry.data);
                break;
            }
            case ConstantPoolTag::Integer:
            {
                const auto& entry = static_cast<const IntegerConstantPoolObj&>(constant);
                out << "Integer " << entry.value;
                break;
            }
            case ConstantPoolTag::Float:
            {
                const auto& entry = static_cast<const FloatConstantPoolObj&>(constant);
                out << "Float " << entry.value;
                break;
            }
            case ConstantPoolTag::Long:
            {
                const auto& entry = static_cast<const LongConstantPoolObj&>(constant);
                out << "Long " << entry.value;
                break;
            }
            case ConstantPoolTag::Double:
            {
                const auto& entry = static_cast<const DoubleConstantPoolObj&>(constant);
                out << "Double " << entry.value;
                break;
            }
            case ConstantPoolTag::Class:
            {
                const auto& entry = static_cast<const ClassConstantPoolObj&>(constant);
                out << "Class " << "#" << entry.nameIndex;
                break;
            }
            case ConstantPoolTag::String:
            {
                const auto& entry = static_cast<const StringConstantPoolObj&>(constant);
                out << "String " << "#" << entry.stringIndex;
                break;
            }
            case ConstantPoolTag::FieldRef:
            {
                const auto& entry = static_cast<const FieldRefConstantPoolObj&>(constant);
                out << "FieldRef " << "#" << entry.classIndex << ".#" << entry.nameAndTypeIndex;
                break;
            }
            case ConstantPoolTag::MethodRef:
            {
                const auto& entry = static_cast<const MethodRefConstantPoolObj&>(constant);
                out << "MethodRef " << "#" << entry.classIndex << ".#" << entry.nameAndTypeIndex;
                break;
            }
            case ConstantPoolTag::InterfaceMethodRef:
            {
                const auto& entry = static_cast<const InterfaceMethodRefConstantPoolObj&>(constant);
                out << "InterfaceMethodRef " << "#" << entry.classIndex << ".#" << entry.nameAndTypeIndex;
                break;
            }
            case ConstantPoolTag::NameAndType:
            {
                const auto& entry = static_cast<const NameAndTypeConstantPoolObj&>(constant);
                out << "NameAndType " << "#" << entry.nameIndex << ":#" << entry.descriptorIndex;
                break;
            }
            case ConstantPoolTag::MethodHandle:
            {
                const auto& entry = static_cast<const MethodHandleConstantPoolObj&>(constant);
                out << "MethodHandle " << static_cast<unsigned>(entry.referenceKind) << " #" << entry.referenceIndex;
                break;
            }
            case ConstantPoolTag::MethodType:
            {
                const auto& entry = static_cast<const MethodTypeConstantPoolObj&>(constant);
                out << "MethodType " << "#" << entry.descriptorIndex;
                break;
            }
            case ConstantPoolTag::Dynamic:
            {
                const auto& entry = static_cast<const DynamicConstantPoolObj&>(constant);
                out << "Dynamic " << entry.bootstrapMethodAttrIndex << ":#" << entry.nameAndTypeIndex;
                break;
            }
            case ConstantPoolTag::InvokeDynamic:
            {
                const auto& entry = static_cast<const InvokeDynamicConstantPoolObj&>(constant);
                out << "InvokeDynamic " << entry.bootstrapMethodAttrIndex << ":#" << entry.nameAndTypeIndex;
                break;
            }
            case ConstantPoolTag::Module:
            {
                const auto& entry = static_cast<const ModuleConstantPoolObj&>(constant);
                out << "Module " << "#" << entry.nameIndex;
                break;
            }
            case ConstantPoolTag::Package:
            {
                const auto& entry = static_cast<const PackageConstantPoolObj&>(constant);
                out << "Package " << "#" << entry.nameIndex;
                break;
            }
        }
    }

    void renderReference(std::ostream& out, uint16_t index, std::optional<ustr_view> value)
    {
        out << '#' << index;
        if (value)
        {
            out << ' ' << javac::render::quoteUtf16(*value);
        }
        else if (index != 0)
        {
            out << " <invalid reference>";
        }
    }

    void renderAttributes(std::ostream& out, const ClassFile& file,
        uint16_t count, const std::vector<AttributeInfo>& attributes, std::string_view indent)
    {
        out << indent << "Attributes (" << count << ")\n";
        for (const auto& attribute : attributes)
        {
            out << indent << "  ";
            renderReference(out, attribute.nameIndex, file.utf8At(attribute.nameIndex));
            out << " (" << attribute.info.size() << " bytes)\n";
        }
    }

    template<typename Member>
    void renderMembers(std::ostream& out, const ClassFile& file, std::string_view label,
        uint16_t count, const std::vector<Member>& members)
    {
        out << label << " (" << count << ")\n";
        for (const auto& member : members)
        {
            out << "  ";
            renderReference(out, member.nameIndex, file.utf8At(member.nameIndex));
            out << ' ';
            renderReference(out, member.descriptorIndex, file.utf8At(member.descriptorIndex));
            out << "  ";
            renderFlags(out, member.accessFlags, member.getFlags());
            out << '\n';
            renderAttributes(out, file, member.attributesCount, member.attributes, "    ");
        }
    }
}

std::string ClassFileRenderTool::render(const Path& path, const javac::bc::ClassFile& file)
{
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    out << "ClassFile  " << path.filename().string() << '\n'
        << "  version: " << file.majorVersion << '.' << file.minorVersion << '\n'
        << "  flags: ";
    renderFlags(out, file.accessFlags, file.getFlags());
    out << "\n  this_class: ";
    renderReference(out, file.thisClass, file.classNameAt(file.thisClass));
    out << "\n  super_class: ";
    renderReference(out, file.superClass, file.classNameAt(file.superClass));
    out << "\nConstant pool (" << file.constantPoolCount << " slots)\n";
    for (std::size_t index = 1; index <= file.constantPool.size(); ++index)
    {
        out << "  #" << index << " = ";
        if (const auto* entry = file.constantAt(index))
        {
            renderConstant(out, *entry);
        }
        else
        {
            out << "<reserved>";
        }
        out << '\n';
    }

    out << "Interfaces (" << file.interfacesCount << ")\n";
    for (const auto index : file.interfaces)
    {
        out << "  ";
        renderReference(out, index, file.classNameAt(index));
        out << '\n';
    }

    renderMembers(out, file, "Fields", file.fieldsCount, file.fields);
    renderMembers(out, file, "Methods", file.methodsCount, file.methods);
    renderAttributes(out, file, file.attributeCount, file.attributes, "");
    return out.str();
}
