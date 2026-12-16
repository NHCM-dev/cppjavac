#ifndef CPPJAVAC_SEMANTICLOOKUP_H
#define CPPJAVAC_SEMANTICLOOKUP_H

#include "SymbolDef.h"

namespace javac::semantic
{
    struct InvocationInfo;

    // Borrows entries from the SemanticResult that resolved this invocation.
    struct ResolvedExecutableCall
    {
        SymbolId targetId;
        const InvocationInfo& invocation;
        const SymbolRecord& symbol;
        const ExecutableSymbol& executable;
        const TypeSymbol& owner;

        [[nodiscard]] bool isStatic() const;
        [[nodiscard]] bool isConstructor() const noexcept;
        [[nodiscard]] bool isInterfaceOwner() const noexcept;
    };
}

#endif //CPPJAVAC_SEMANTICLOOKUP_H
