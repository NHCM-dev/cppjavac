#ifndef CPPJAVAC_TYPEDLOWERINGWALKER_H
#define CPPJAVAC_TYPEDLOWERINGWALKER_H

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <type_traits>

#include "LoweringWalker.h"
#include "main/semantic/semanticdefs/SemanticResult.h"

namespace javac
{
    class TypedLoweringWalker : public LoweringWalker
    {
        uint32_t lastTypeId = 0;

    protected:
        using TypeId = semantic::TypeId;
        semantic::SemanticResult& semantics;

        explicit TypedLoweringWalker(semantic::SemanticResult& semantics);
        [[nodiscard]] TypeId erasureBound(TypeId type) const;

        template<class Record>
        TypeId internType(Record record);
    };

    template<class Record>
    semantic::TypeId TypedLoweringWalker::internType(Record record)
    {
        for (const auto& [id, type] : semantics.types)
        {
            if (const auto* existing = std::get_if<Record>(&type))
            {
                if constexpr (std::is_same_v<Record, PrimitiveType>)
                {
                    if (*existing == record)
                        return id;
                } else if constexpr (std::is_same_v<Record, semantic::ArrayType>)
                {
                    if (existing->component == record.component)
                        return id;
                } else if (existing->declaration == record.declaration && existing->arguments.empty()
                    && existing->enclosingType == TypeId::Invalid && !existing->isRaw)
                {
                    return id;
                }
            }
        }
        if (lastTypeId == std::numeric_limits<uint32_t>::max())
            throw std::length_error("No semantic type IDs available for conversion");
        const TypeId id{++lastTypeId};
        semantics.types.emplace(id, record);
        return id;
    }
}

#endif //CPPJAVAC_TYPEDLOWERINGWALKER_H
