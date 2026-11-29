//
// Created by NHCM on 2026/11/28.
//

#ifndef CPPJAVAC_SEMANTICDEF_H
#define CPPJAVAC_SEMANTICDEF_H

namespace javac::semantic
{
    enum class SymbolType
    {
        Package,
        Module,
        Interface,
        Class,
        Field,
        Method,
        Local,
        Parameter
    };
} // javac

#endif //CPPJAVAC_SEMANTICDEF_H
