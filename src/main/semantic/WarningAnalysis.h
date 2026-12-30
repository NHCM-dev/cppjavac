#pragma once

#include "semanticdefs/SemanticResult.h"
#include "main/core/JavacConfig.h"

namespace javac
{
    struct CompileRtData;

    namespace semantic
    {
        struct ApiFlags
        {
            bool deprecated = false;
            bool removal = false;
            bool restricted = false;
            bool preview = false;
            bool malformed = false;
            bool valueBased = false;
        };

        using ApiMetadata = std::unordered_map<SymbolId, ApiFlags>;
        void checkWarnings(const JavacConfig& config, CompileRtData& data, ApiMetadata metadata);
    }
}
