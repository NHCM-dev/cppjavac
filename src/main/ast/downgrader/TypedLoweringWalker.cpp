#include "TypedLoweringWalker.h"

namespace javac
{
    TypedLoweringWalker::TypedLoweringWalker(semantic::SemanticResult& semantics) : semantics(semantics)
    {
        for (const auto& entry : semantics.types)
            lastTypeId = std::max(lastTypeId, static_cast<uint32_t>(entry.first));
    }

    semantic::TypeId TypedLoweringWalker::erasureBound(TypeId type) const
    {
        // Type variables and captures have at most one leftmost erasure bound.
        for (std::size_t i = 0; i < semantics.types.size(); ++i)
        {
            const auto* record = semantics.findType(type);
            if (!record)
                return TypeId::Invalid;
            if (const auto* variable = std::get_if<semantic::TypeVariable>(record))
            {
                const auto& bounds = semantics.requireTypeParameter(variable->declaration).upperBounds;
                type = bounds.empty() ? TypeId::Invalid : bounds.front();
            } else if (const auto* capture = std::get_if<semantic::CapturedType>(record))
            {
                type = capture->upperBound;
            } else if (const auto* intersection = std::get_if<semantic::IntersectionType>(record))
            {
                type = intersection->bounds.empty() ? TypeId::Invalid : intersection->bounds.front();
            } else
            {
                return type;
            }
        }
        return TypeId::Invalid;
    }
}
