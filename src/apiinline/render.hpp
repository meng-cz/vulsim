#pragma once

#include "utils.hpp"

namespace apiinline {
string packedSlice(const string &root, const FlatField &field);
string packPort(const string &port, unsigned width, const vector<FlatField> &fields, const string &index = "P");

string uintExtractExpr(const string &var, uint32_t high, uint32_t low);

string castToLvalueTypeExpr(const string &lvalue_expr, const string &value_expr);

string packFlatFieldValueExpr(const string &value_expr, const FlatField &field);

string unpackFlatFieldValueExpr(
    const string &lvalue_expr,
    const string &value_expr,
    const FlatField &field
);

string flatFieldValueExpr(const string &root, const string &flat_name);

string enumDefaultValueExpr(
    const VulStaticTypeSignature &type,
    const VulStaticBundleLib &bundlelib
);

string defaultValueExprForType(
    const VulStaticTypeSignature &type,
    const VulStaticBundleLib &bundlelib
);

size_t findLogicSubmoduleFunctionStart(const string &code);

size_t findLogicSubmoduleBodyInsertion(const string &code);

InlineCode normalizeTemplateLambdaCalls(
    const vector<string> &lines,
    const VulDebugLocs &debug,
    InlineTokenCache *cache = nullptr
);

} // namespace apiinline
