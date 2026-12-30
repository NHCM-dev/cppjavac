//
// Created by NHCM on 2026/12/2.
//

#include "ClassFileDef.h"
#include "AttributeDef.h"

#include <algorithm>
#include "main/util/DataUtil.h"
#include <limits>
#include <stdexcept>

#include "main/tool/HexReader.h"

namespace javac::bc
{
    static uint16_t checkedTableCount(std::size_t count)
    {
        if (count > std::numeric_limits<uint16_t>::max())
        {
            throw std::length_error("Class file table exceeds the u2 count limit");
        }
        return static_cast<uint16_t>(count);
    }

    uint16_t FieldInfo::getAttributeCount() const
    {
        return checkedTableCount(attributes.size());
    }

    uint16_t MethodInfo::getAttributeCount() const
    {
        return checkedTableCount(attributes.size());
    }

    void ClassFile::setVersion(uint16_t major, uint16_t minor) noexcept
    {
        majorVersion = major;
        minorVersion = minor;
    }

    uint16_t ClassFile::getConstantPoolCount() const noexcept
    {
        return static_cast<uint16_t>(constantPool.size() + 1);
    }

    uint16_t ClassFile::getInterfaceCount() const noexcept
    {
        return static_cast<uint16_t>(interfaces.size());
    }

    uint16_t ClassFile::getFieldCount() const noexcept
    {
        return static_cast<uint16_t>(fields.size());
    }

    uint16_t ClassFile::getMethodCount() const noexcept
    {
        return static_cast<uint16_t>(methods.size());
    }

    uint16_t ClassFile::getAttributeCount() const noexcept
    {
        return static_cast<uint16_t>(attributes.size());
    }

    uint16_t ClassFile::addConstant(uptr<ConstantPoolObj> constant)
    {
        if (!constant)
        {
            throw std::invalid_argument("Cannot add an empty constant pool entry");
        }
        const bool wide = constant->tag == ConstantPoolTag::Long || constant->tag == ConstantPoolTag::Double;
        const std::size_t slot = constantPool.size();
        const std::size_t size = slot + (wide ? 2 : 1);
        checkedTableCount(size + 1);
        constantPool.resize(size);
        constantPool[slot] = smove(constant);
        return static_cast<uint16_t>(slot + 1);
    }

    void ClassFile::addInterface(uint16_t index)
    {
        checkedTableCount(interfaces.size() + 1);
        interfaces.push_back(index);
    }

    void ClassFile::addField(FieldInfo field)
    {
        checkedTableCount(fields.size() + 1);
        checkedTableCount(field.attributes.size());
        fields.push_back(smove(field));
    }

    void ClassFile::addMethod(MethodInfo method)
    {
        checkedTableCount(methods.size() + 1);
        checkedTableCount(method.attributes.size());
        methods.push_back(smove(method));
    }

    void ClassFile::addAttribute(AttributeInfo attribute)
    {
        checkedTableCount(attributes.size() + 1);
        attributes.push_back(smove(attribute));
    }

    opt<ustr_view> ClassFile::getSignature(std::span<const AttributeInfo> entries) const
    {
        const AttributeInfo* attribute = findAttribute<SignatureAttr>(entries);
        if (!attribute || attribute->bytes().size() != sizeof(uint16_t))
        {
            return std::nullopt;
        }
        return utf8At(SignatureAttr(*attribute).signatureIndex());
    }

    std::string_view classFileErrorMessage(BCExceptionType type)
    {
        switch (type)
        {
            case BCExceptionType::OutOfRange: return "unexpected end of class file";
            case BCExceptionType::MagicNumberMismatch: return "invalid class file magic number";
            case BCExceptionType::InvalidConstantPoolTag: return "invalid constant pool tag";
            case BCExceptionType::InvalidConstantPoolCount: return "invalid constant pool count";
            case BCExceptionType::InvalidModifiedUtf8: return "invalid Modified UTF-8";
        }
        return "invalid class file";
    }

    static constexpr std::pair<PrimitiveType, char16_t> primitiveDescriptors[] = {
        {PrimitiveType::Boolean, u'Z'},
        {PrimitiveType::Byte, u'B'},
        {PrimitiveType::Short, u'S'},
        {PrimitiveType::Char, u'C'},
        {PrimitiveType::Int, u'I'},
        {PrimitiveType::Long, u'J'},
        {PrimitiveType::Float, u'F'},
        {PrimitiveType::Double, u'D'}
    };

    template<typename Flag, std::size_t Size>
    static std::vector<Flag> collectFlags(uint16_t flags, const Flag (&knownFlags)[Size])
    {
        std::vector<Flag> result;
        for (const auto flag : knownFlags)
        {
            if (hasFlag(flags, flag))
            {
                result.push_back(flag);
            }
        }
        return result;
    }

    template<typename AccessFlag>
    static std::vector<FlagType> memberModifiers(uint16_t bits)
    {
        constexpr std::pair<AccessFlag, FlagType> flags[] = {
            {AccessFlag::PUBLIC, FlagType::Public},
            {AccessFlag::PRIVATE, FlagType::Private},
            {AccessFlag::PROTECTED, FlagType::Protected},
            {AccessFlag::STATIC, FlagType::Static},
            {AccessFlag::FINAL, FlagType::Final}
        };

        std::vector<FlagType> modifiers;
        for (const auto& [access, modifier] : flags)
        {
            if (hasFlag(bits, access))
            {
                modifiers.push_back(modifier);
            }
        }
        return modifiers;
    }

    static opt<FieldDescriptor> readFieldDescriptor(ustr_view& descriptor)
    {
        FieldDescriptor type;
        while (descriptor.starts_with(u'['))
        {
            ++type.dimensions;
            descriptor.remove_prefix(1);
        }

        if (descriptor.empty())
        {
            return std::nullopt;
        }

        const char16_t code = descriptor.front();
        descriptor.remove_prefix(1);
        for (const auto& [primitive, tag] : primitiveDescriptors)
        {
            if (tag == code)
            {
                type.elementType = primitive;
                return type;
            }
        }

        const std::size_t end = descriptor.find(u';');
        if (code != u'L' || end == ustr_view::npos || !isValidJvmInternalClassName(descriptor.substr(0, end)))
        {
            return std::nullopt;
        }
        type.elementType = descriptor.substr(0, end);
        descriptor.remove_prefix(end + 1);
        return type;
    }

    char16_t primitiveDescriptorCode(PrimitiveType type)
    {
        for (const auto& [primitive, code] : primitiveDescriptors)
        {
            if (primitive == type)
            {
                return code;
            }
        }
        return u'\0';
    }

    opt<FieldDescriptor> parseFieldDescriptor(ustr_view descriptor)
    {
        opt<FieldDescriptor> type = readFieldDescriptor(descriptor);
        return descriptor.empty() ? type : std::nullopt;
    }

    opt<MethodDescriptor> parseMethodDescriptor(ustr_view descriptor)
    {
        if (!descriptor.starts_with(u'('))
        {
            return std::nullopt;
        }
        descriptor.remove_prefix(1);

        MethodDescriptor method;
        while (!descriptor.starts_with(u')'))
        {
            const opt<FieldDescriptor> parameter = readFieldDescriptor(descriptor);
            if (!parameter)
            {
                return std::nullopt;
            }
            method.parameters.push_back(*parameter);
        }
        descriptor.remove_prefix(1);

        if (descriptor != u"V")
        {
            method.returnType = parseFieldDescriptor(descriptor);
            if (!method.returnType)
            {
                return std::nullopt;
            }
        }
        return method;
    }

    ConstantPoolTag* ConstantPoolTagFromU1(uint8_t u1)
    {
        const auto tag = static_cast<ConstantPoolTag>(u1);
        switch (tag)
        {
            case ConstantPoolTag::Utf8:
            case ConstantPoolTag::Integer:
            case ConstantPoolTag::Float:
            case ConstantPoolTag::Long:
            case ConstantPoolTag::Double:
            case ConstantPoolTag::Class:
            case ConstantPoolTag::String:
            case ConstantPoolTag::FieldRef:
            case ConstantPoolTag::MethodRef:
            case ConstantPoolTag::InterfaceMethodRef:
            case ConstantPoolTag::NameAndType:
            case ConstantPoolTag::MethodHandle:
            case ConstantPoolTag::MethodType:
            case ConstantPoolTag::Dynamic:
            case ConstantPoolTag::InvokeDynamic:
            case ConstantPoolTag::Module:
            case ConstantPoolTag::Package:
                return new ConstantPoolTag(tag);
        }

        return nullptr;
    }

    template<typename AccessFlag, std::size_t N>
    static uint16_t encodeAccessFlags(std::span<const FlagType> modifiers,
        std::initializer_list<AccessFlag> extra, const std::pair<FlagType, AccessFlag> (&mapping)[N]) noexcept
    {
        uint16_t result = 0;
        for (const auto& [modifier, flag] : mapping)
        {
            if (jcutils::contains(modifiers, modifier))
            {
                result |= static_cast<uint16_t>(flag);
            }
        }
        for (AccessFlag flag : extra)
        {
            result |= static_cast<uint16_t>(flag);
        }
        return result;
    }

    uint16_t makeClassAccessFlags(std::span<const FlagType> modifiers,
        std::initializer_list<ClassAccessFlag> extra) noexcept
    {
        using Flag = ClassAccessFlag;
        constexpr std::pair<FlagType, Flag> mapping[] = {
            {FlagType::Public, Flag::PUBLIC},
            {FlagType::Final, Flag::FINAL},
            {FlagType::Abstract, Flag::ABSTRACT}
        };
        return encodeAccessFlags(modifiers, extra, mapping);
    }

    uint16_t makeInnerClassAccessFlags(std::span<const FlagType> modifiers,
        std::initializer_list<InnerClassAccessFlag> extra) noexcept
    {
        using Flag = InnerClassAccessFlag;
        constexpr std::pair<FlagType, Flag> mapping[] = {
            {FlagType::Public, Flag::PUBLIC},
            {FlagType::Private, Flag::PRIVATE},
            {FlagType::Protected, Flag::PROTECTED},
            {FlagType::Static, Flag::STATIC},
            {FlagType::Final, Flag::FINAL},
            {FlagType::Abstract, Flag::ABSTRACT}
        };
        return encodeAccessFlags(modifiers, extra, mapping);
    }

    uint16_t makeFieldAccessFlags(std::span<const FlagType> modifiers,
        std::initializer_list<FieldAccessFlag> extra) noexcept
    {
        using Flag = FieldAccessFlag;
        constexpr std::pair<FlagType, Flag> mapping[] = {
            {FlagType::Public, Flag::PUBLIC},
            {FlagType::Private, Flag::PRIVATE},
            {FlagType::Protected, Flag::PROTECTED},
            {FlagType::Static, Flag::STATIC},
            {FlagType::Final, Flag::FINAL},
            {FlagType::Volatile, Flag::VOLATILE},
            {FlagType::Transient, Flag::TRANSIENT}
        };
        return encodeAccessFlags(modifiers, extra, mapping);
    }

    uint16_t makeMethodAccessFlags(std::span<const FlagType> modifiers, LangLevel target,
        std::initializer_list<MethodAccessFlag> extra) noexcept
    {
        using Flag = MethodAccessFlag;
        constexpr std::pair<FlagType, Flag> mapping[] = {
            {FlagType::Public, Flag::PUBLIC},
            {FlagType::Private, Flag::PRIVATE},
            {FlagType::Protected, Flag::PROTECTED},
            {FlagType::Static, Flag::STATIC},
            {FlagType::Final, Flag::FINAL},
            {FlagType::Synchronized, Flag::SYNCHRONIZED},
            {FlagType::Native, Flag::NATIVE},
            {FlagType::Abstract, Flag::ABSTRACT},
            {FlagType::Strictfp, Flag::STRICT}
        };
        const uint16_t flags = encodeAccessFlags(modifiers, extra, mapping);
        const uint16_t major = classFileMajorVersion(target);
        return major >= 46 && major <= 60 ? flags : flags & ~static_cast<uint16_t>(Flag::STRICT);
    }

    bool hasFlag(uint16_t flags, ClassAccessFlag flag)
    {
        return (flags & static_cast<uint16_t>(flag)) != 0;
    }

    std::vector<ClassAccessFlag> getClassFlags(uint16_t flags)
    {
        constexpr ClassAccessFlag knownFlags[] = {
            ClassAccessFlag::PUBLIC,
            ClassAccessFlag::FINAL,
            ClassAccessFlag::SUPER,
            ClassAccessFlag::INTERFACE,
            ClassAccessFlag::ABSTRACT,
            ClassAccessFlag::SYNTHETIC,
            ClassAccessFlag::ANNOTATION,
            ClassAccessFlag::ENUM,
            ClassAccessFlag::MODULE
        };

        return collectFlags(flags, knownFlags);
    }

    opt<ustr_view> FieldInfo::getName(const ClassFile& classFile) const
    {
        return classFile.utf8At(this->nameIndex);
    }
    opt<ustr_view> FieldInfo::getDescriptor(const ClassFile& classFile) const
    {
        return classFile.utf8At(this->descriptorIndex);
    }

    std::vector<FlagType> FieldInfo::getModifiers() const
    {
        return memberModifiers<FieldAccessFlag>(accessFlags);
    }

    opt<ConstantValue> FieldInfo::getConstantValue(const ClassFile& classFile, const FieldDescriptor& type) const
    {
        if (!hasFlag(accessFlags, FieldAccessFlag::FINAL) || type.dimensions != 0)
        {
            return std::nullopt;
        }

        const AttributeInfo* attribute = classFile.findAttribute<ConstantValAttr>(attributes);
        if (!attribute || attribute->bytes().size() != sizeof(uint16_t))
        {
            return std::nullopt;
        }

        const uint16_t index = ConstantValAttr(*attribute).constantIndex();
        const PrimitiveType* primitive = std::get_if<PrimitiveType>(&type.elementType);
        if (!primitive)
        {
            const opt<ustr_view> text = std::get<ustr_view>(type.elementType) == JVM_STRING_CLASS
                ? classFile.stringAt(index) : std::nullopt;
            return text ? opt<ConstantValue>{ustr(*text)} : std::nullopt;
        }

        if (const auto* integer = classFile.constantAt<IntegerConstantPoolObj>(index))
        {
            switch (*primitive)
            {
                case PrimitiveType::Boolean: return integer->value != 0;
                case PrimitiveType::Byte:
                case PrimitiveType::Short:
                case PrimitiveType::Char:
                case PrimitiveType::Int: return castConstantValue(integer->value, *primitive);
                default: return std::nullopt;
            }
        }
        if (const auto* value = classFile.constantAt<FloatConstantPoolObj>(index);
            value && *primitive == PrimitiveType::Float)
        {
            return value->value;
        }
        if (const auto* value = classFile.constantAt<LongConstantPoolObj>(index);
            value && *primitive == PrimitiveType::Long)
        {
            return value->value;
        }
        if (const auto* value = classFile.constantAt<DoubleConstantPoolObj>(index);
            value && *primitive == PrimitiveType::Double)
        {
            return value->value;
        }
        return std::nullopt;
    }

    opt<ustr_view> MethodInfo::getName(const ClassFile& classFile) const
    {
        return classFile.utf8At(this->nameIndex);
    }
    opt<ustr_view> MethodInfo::getDescriptor(const ClassFile& classFile) const
    {
        return classFile.utf8At(this->descriptorIndex);
    }

    std::vector<FlagType> MethodInfo::getModifiers() const
    {
        std::vector<FlagType> modifiers = memberModifiers<MethodAccessFlag>(accessFlags);
        if (hasFlag(accessFlags, MethodAccessFlag::ABSTRACT))
        {
            modifiers.push_back(FlagType::Abstract);
        }
        if (hasFlag(accessFlags, MethodAccessFlag::NATIVE))
        {
            modifiers.push_back(FlagType::Native);
        }
        return modifiers;
    }

    std::vector<ustr_view> MethodInfo::getExceptionNames(const ClassFile& classFile) const
    {
        const AttributeInfo* attribute = classFile.findAttribute<ExceptionsAttr>(attributes);
        if (!attribute || attribute->bytes().size() < sizeof(uint16_t))
        {
            return {};
        }
        const ExceptionsAttr exceptions(*attribute);
        const std::size_t count = exceptions.exceptionCount();
        if (attribute->bytes().size() != sizeof(uint16_t) * (count + 1))
        {
            return {};
        }
        std::vector<ustr_view> names;
        for (std::size_t i = 0; i < count; ++i)
        {
            if (const opt<ustr_view> name = classFile.classNameAt(exceptions.exceptionIndexAt(i)))
            {
                names.push_back(*name);
            }
        }
        return names;
    }

    bool hasFlag(uint16_t flags, InnerClassAccessFlag flag)
    {
        return (flags & static_cast<uint16_t>(flag)) != 0;
    }

    bool hasFlag(uint16_t flags, FieldAccessFlag flag)
    {
        return (flags & static_cast<uint16_t>(flag)) != 0;
    }

    std::vector<FieldAccessFlag> getFieldFlags(uint16_t flags)
    {
        constexpr FieldAccessFlag knownFlags[] = {
            FieldAccessFlag::PUBLIC,
            FieldAccessFlag::PRIVATE,
            FieldAccessFlag::PROTECTED,
            FieldAccessFlag::STATIC,
            FieldAccessFlag::FINAL,
            FieldAccessFlag::VOLATILE,
            FieldAccessFlag::TRANSIENT,
            FieldAccessFlag::SYNTHETIC,
            FieldAccessFlag::ENUM
        };
        return collectFlags(flags, knownFlags);
    }

    std::vector<FieldAccessFlag> getFieldFlags(const FieldInfo& field)
    {
        return getFieldFlags(field.accessFlags);
    }

    bool hasFlag(uint16_t flags, MethodAccessFlag flag)
    {
        return (flags & static_cast<uint16_t>(flag)) != 0;
    }

    std::vector<MethodAccessFlag> getMethodFlags(uint16_t flags)
    {
        constexpr MethodAccessFlag knownFlags[] = {
            MethodAccessFlag::PUBLIC,
            MethodAccessFlag::PRIVATE,
            MethodAccessFlag::PROTECTED,
            MethodAccessFlag::STATIC,
            MethodAccessFlag::FINAL,
            MethodAccessFlag::SYNCHRONIZED,
            MethodAccessFlag::BRIDGE,
            MethodAccessFlag::VARARGS,
            MethodAccessFlag::NATIVE,
            MethodAccessFlag::ABSTRACT,
            MethodAccessFlag::STRICT,
            MethodAccessFlag::SYNTHETIC
        };
        return collectFlags(flags, knownFlags);
    }

    std::vector<MethodAccessFlag> getMethodFlags(const MethodInfo& method)
    {
        return getMethodFlags(method.accessFlags);
    }

    opt<ustr_view> getThisClass(ClassFile& classFile)
    {
        return classFile.getClassName();
    }

    opt<ustr_view> getSuperClass(ClassFile& classFile)
    {
        if (classFile.getSuperClassIndex() != 0)
        {
            return classFile.getSuperClassName();
        }
        return JVM_OBJECT_CLASS;
    }

    std::vector<ClassAccessFlag> getClassFlags(ClassFile& classFile)
    {
        return classFile.getFlags();
    }

    bool ClassFile::hasAccessFlag(ClassAccessFlag flag) const
    {
        return hasFlag(accessFlags, flag);
    }

    bool ClassFile::isInterface() const { return hasAccessFlag(ClassAccessFlag::INTERFACE); }
    bool ClassFile::isAnnotation() const { return hasAccessFlag(ClassAccessFlag::ANNOTATION); }
    bool ClassFile::isEnum() const { return hasAccessFlag(ClassAccessFlag::ENUM); }
    bool ClassFile::isModule() const { return hasAccessFlag(ClassAccessFlag::MODULE); }

    opt<ClassFile::ModuleDescriptor> ClassFile::getModuleDescriptor() const
    {
        const AttributeInfo* attribute = findAttribute<ModuleAttr>();
        if (!attribute)
        {
            return std::nullopt;
        }
        const auto moduleName = [&](uint16_t index) -> opt<ustr_view>
        {
            const ModuleConstantPoolObj* module = constantAt<ModuleConstantPoolObj>(index);
            if (module)
            {
                return utf8At(module->nameIndex);
            }
            return std::nullopt;
        };
        HexReader reader(attribute->bytes());
        const opt<ustr_view> name = moduleName(reader.readU2());
        if (!name)
        {
            return std::nullopt;
        }
        ModuleDescriptor descriptor{.name = *name};
        reader.skip(4); // module_flags and module_version_index
        const uint16_t requiresCount = reader.readU2();
        for (uint16_t i = 0; i < requiresCount; ++i)
        {
            const opt<ustr_view> target = moduleName(reader.readU2());
            const uint16_t flags = reader.readU2();
            reader.skip(2); // requires_version_index
            if (!target)
            {
                return std::nullopt;
            }
            const auto hasRequirementFlag = [&](ModuleRequirementFlag flag)
            {
                return (flags & static_cast<uint16_t>(flag)) != 0;
            };
            descriptor.requirements.push_back({*target, hasRequirementFlag(ModuleRequirementFlag::Transitive),
                                               hasRequirementFlag(ModuleRequirementFlag::StaticPhase)});
        }
        const uint16_t exportsCount = reader.readU2();
        for (uint16_t i = 0; i < exportsCount; ++i)
        {
            const PackageConstantPoolObj* package = constantAt<PackageConstantPoolObj>(reader.readU2());
            if (!package)
            {
                return std::nullopt;
            }
            const opt<ustr_view> packageName = utf8At(package->nameIndex);
            if (!packageName)
            {
                return std::nullopt;
            }
            reader.skip(2); // exports_flags
            ModuleExport& entry = descriptor.exports.emplace_back(ModuleExport{.package = *packageName});
            const uint16_t targetCount = reader.readU2();
            for (uint16_t j = 0; j < targetCount; ++j)
            {
                const opt<ustr_view> target = moduleName(reader.readU2());
                if (!target)
                {
                    return std::nullopt;
                }
                entry.targets.push_back(*target);
            }
        }
        if (const AttributeInfo* packages = findAttribute<ModulePackagesAttr>())
        {
            HexReader entries(packages->bytes());
            const uint16_t count = entries.readU2();
            for (uint16_t i = 0; i < count; ++i)
            {
                const PackageConstantPoolObj* package = constantAt<PackageConstantPoolObj>(entries.readU2());
                if (package)
                {
                    if (const opt<ustr_view> value = utf8At(package->nameIndex))
                    {
                        descriptor.packages.push_back(*value);
                    }
                }
            }
        }
        return descriptor;
    }
    bool ClassFile::isRecord() const noexcept { return findAttribute<RecordAttr>() != nullptr; }

    opt<ustr_view> ClassFile::getClassName() const noexcept
    {
        return classNameAt(thisClass);
    }

    opt<ustr_view> ClassFile::getSuperClassName() const noexcept
    {
        return classNameAt(superClass);
    }

    opt<ustr_view> ClassFile::getPackageName() const noexcept
    {
        const auto name = getClassName();
        if (!name)
        {
            return std::nullopt;
        }

        const auto separator = name->rfind(u'/');
        return separator == ustr_view::npos ? name->substr(0, 0) : name->substr(0, separator);
    }

    opt<ustr_view> ClassFile::getSimpleClassName() const noexcept
    {
        const auto name = getClassName();
        if (!name)
        {
            return std::nullopt;
        }

        const auto separator = name->rfind(u'/');
        return separator == ustr_view::npos ? *name : name->substr(separator + 1);
    }

    opt<ClassFile::InnerClassInfo> ClassFile::getInnerClassInfo() const
    {
        const auto name = getClassName();
        const auto* attribute = findAttribute<InnerClassesAttr>();
        if (!name || !attribute)
        {
            return std::nullopt;
        }

        HexReader reader(attribute->bytes());
        const auto count = reader.readU2();
        for (uint16_t i = 0; i < count; ++i)
        {
            const auto innerIndex = reader.readU2();
            const auto outerIndex = reader.readU2();
            const auto nameIndex = reader.readU2();
            const auto flags = reader.readU2();
            if (classNameAt(innerIndex) == name)
            {
                return InnerClassInfo{
                    .outerName = classNameAt(outerIndex),
                    .simpleName = utf8At(nameIndex),
                    .accessFlags = flags
                };
            }
        }
        return std::nullopt;
    }

    opt<std::vector<ustr>> ClassFile::getPermittedSubclassBinaryNames() const
    {
        const auto* attribute = findAttribute<PermittedSubclassesAttr>();
        if (!attribute)
        {
            return std::nullopt;
        }

        HexReader reader(attribute->bytes());
        const auto count = reader.readU2();
        std::vector<ustr> names;
        names.reserve(count);
        for (uint16_t i = 0; i < count; ++i)
        {
            if (const auto name = classNameAt(reader.readU2()))
            {
                auto& binaryName = names.emplace_back(*name);
                std::ranges::replace(binaryName, u'/', u'.');
            }
        }
        return names;
    }

    opt<ustr_view> ClassFile::interfaceNameAt(std::size_t index) const noexcept
    {
        if (index >= interfaces.size())
        {
            return std::nullopt;
        }
        return classNameAt(interfaces[index]);
    }

    const FieldInfo* ClassFile::findField(ustr_view name, ustr_view descriptor) const
    {
        for (const auto& field : fields)
        {
            if (field.getName(*this) == name && field.getDescriptor(*this) == descriptor)
            {
                return &field;
            }
        }
        return nullptr;
    }

    const MethodInfo* ClassFile::findMethod(ustr_view name, ustr_view descriptor) const
    {
        for (const auto& method : methods)
        {
            if (method.getName(*this) == name && method.getDescriptor(*this) == descriptor)
            {
                return &method;
            }
        }
        return nullptr;
    }

    const AttributeInfo* ClassFile::findAttribute(ustr_view name) const noexcept
    {
        return findAttribute(attributes, name);
    }

    const AttributeInfo* ClassFile::findAttribute(
        std::span<const AttributeInfo> entries, ustr_view name) const noexcept
    {
        for (const auto& attribute : entries)
        {
            if (utf8At(attribute.nameIndex) == name)
            {
                return &attribute;
            }
        }
        return nullptr;
    }

    const ConstantPoolObj* ClassFile::constantAt(std::size_t index) const noexcept
    {
        if (index == 0 || index > constantPool.size())
        {
            return nullptr;
        }
        return constantPool[index - 1].get();
    }

    opt<ustr_view> ClassFile::utf8At(std::size_t index) const noexcept
    {
        if (const auto* entry = constantAt<Utf8ConstantPoolObj>(index))
        {
            return ustr_view(entry->data);
        }
        return std::nullopt;
    }

    opt<ustr_view> ClassFile::stringAt(std::size_t index) const noexcept
    {
        if (const auto* entry = constantAt<StringConstantPoolObj>(index))
        {
            return utf8At(entry->stringIndex);
        }
        return std::nullopt;
    }

    opt<ustr_view> ClassFile::classNameAt(std::size_t index) const noexcept
    {
        if (const auto* entry = constantAt<ClassConstantPoolObj>(index))
        {
            return utf8At(entry->nameIndex);
        }
        return std::nullopt;
    }

    opt<ClassFile::NameAndType> ClassFile::nameAndTypeAt(std::size_t index) const noexcept
    {
        const auto* entry = constantAt<NameAndTypeConstantPoolObj>(index);
        if (!entry)
        {
            return std::nullopt;
        }

        const auto name = utf8At(entry->nameIndex);
        const auto descriptor = utf8At(entry->descriptorIndex);
        if (!name || !descriptor)
        {
            return std::nullopt;
        }
        return NameAndType{*name, *descriptor};
    }
}
