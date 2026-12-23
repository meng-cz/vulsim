// Copyright (c) 2025 Meng Chengzhen, in Shandong University
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#pragma once

#include "module/transactions.hpp"
#include "rtl_ports.hpp"
#include <unordered_set>

namespace rtlgen::detail {

struct RTLGenContext;
string declaredSignal(const string &line);

// The only user names emitted directly as SV declarations are children
// and ordinary registers. Preserve public pin names when they conflict.
class UserIdentifiers {
    std::unordered_set<string> occupied{"clk", "rstn"};
public:
    explicit UserIdentifiers(const RTLGenContext &ctx);
    string emit(const string &name, vector<string> &lines) const;
};

struct ArgPort {
    string name;
    VulStaticTypeSignature type;
    uint32_t width;
    vector<FlatField> flat_fields;
};

string uintExtractExpr(const string &var, uint32_t high, uint32_t low);
string typedExtractExpr(const FlatField &field, const string &var);
string packFlatFieldExpr(const FlatField &field, const string &value_expr);
string flatFieldValueExpr(const string &root, const string &flat_name);
string reqservFieldValueExpr(const string &root, const string &decl_name, const string &flat_name);
string reqservArraySuffix(uint32_t idx);
ArgPort procArg(const VulStaticArg &arg, const VulStaticBundleLib &bundlelib);
string reqservValueArgList(const VulStaticReqServ &reqserv);

} // namespace rtlgen::detail
