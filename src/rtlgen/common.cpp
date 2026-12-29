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

#include "detail.hpp"
#include "common.hpp"
#include "backend/rtl_names.hpp"
#include "apiinline/render.hpp"
#include <cctype>

namespace rtlgen {
namespace detail {
// The VUL framework and RTLzz emit one declaration per line. Only accept
// declarations here: a use, debug comment or child port is not a new signal.
string declaredSignal(const string &line) {
    auto i = line.find_first_not_of(" \t");
    if (i == string::npos) return {};
    auto token = [&]() {
        auto begin = i;
        while (i < line.size() && (std::isalnum(static_cast<unsigned char>(line[i])) ||
                                   line[i] == '_' || line[i] == '$')) ++i;
        auto value = line.substr(begin, i - begin);
        i = line.find_first_not_of(" \t", i);
        return value;
    };
    const auto kind = token();
    if (kind != "logic" && kind != "wire" && kind != "reg" && kind != "input" &&
        kind != "output" && kind != "inout") return {};
    while (i < line.size()) {
        if (line[i] == '[') {
            auto end = line.find(']', i);
            if (end == string::npos) return {};
            i = line.find_first_not_of(" \t", end + 1);
        } else {
            auto name = token();
            if (name != "logic" && name != "wire" && name != "reg" &&
                name != "signed" && name != "unsigned") return name;
        }
    }
    return {};
}

UserIdentifiers::UserIdentifiers(const RTLGenContext &ctx) {
    for (const auto &port : ctx.rtl_ports) occupied.insert(declaredSignal(port));
    for (const auto &decl : ctx.rtl_decl) occupied.insert(declaredSignal(decl));
}

string UserIdentifiers::emit(const string &name, vector<string> &lines) const {
    if (!occupied.contains(name) && !pred::rtl_names::isSystemVerilogKeyword(name))
        return name;
    // The VUL parser reserves __vul_ and generated wires use other prefixes.
    // Keep original names in HLS, endpoint lookups and instance paths.
    const auto emitted = "__vul_sv_" + name;
    lines.push_back("// VUL_SV_NAME " + name + " " + emitted + "\n");
    return emitted;
}

void addArrayPort(RTLGenContext &ctx, string &inst, const string &prefix, unsigned count,
                  const string &name, unsigned width, bool input) {
    const string wire = prefix + name;
    const string size = std::to_string(count);
    const string element = width ? "Int<" + std::to_string(width) + ">" : "bool";
    const string type = "std::array<" + element + ", " + size + ">";
    const string range = width ? "[" + std::to_string(width - 1) + ":0] " : "";
    ctx.hls_arguments.push_back(input ? "const " + type + " " + wire : type + " &" + wire);
    if (!input) {
        for (unsigned i = 0; i < count; ++i)
            ctx.hls_init.push_back(wire + "[" + std::to_string(i) + "] = 0;\n");
    }
    ctx.rtl_decl.push_back("wire " + range + wire + "[" + size + "];\n");
    ctx.rtl_logicports.push_back("." + wire + "(" + wire + ")");
    inst += ",\n  ." + name + "(" + wire + ")";
}

string uintExtractExpr(const string &var, uint32_t high, uint32_t low) {
    return var + ".at<" + std::to_string(high) + ", " + std::to_string(low) + ">()";
}

string typedExtractExpr(const FlatField &field, const string &var) {
    return apiinline::unpackFlatFieldValueExpr(
        field.name,
        uintExtractExpr(var, field.offset + field.width - 1, field.offset),
        field);
}

string packFlatFieldExpr(const FlatField &field, const string &value_expr) {
    return apiinline::packFlatFieldValueExpr(value_expr, field);
}

string flatFieldValueExpr(const string &root, const string &flat_name) {
    if (flat_name == "value") {
        return root;
    }
    if (flat_name == root) {
        return root;
    }
    constexpr const char *value_prefix = "value.";
    if (flat_name.rfind(value_prefix, 0) == 0) {
        return root + "." + flat_name.substr(std::char_traits<char>::length(value_prefix));
    }
    constexpr const char *value_index_prefix = "value[";
    if (flat_name.rfind(value_index_prefix, 0) == 0) {
        return root + flat_name.substr(std::char_traits<char>::length("value"));
    }
    const string prefix = root + ".";
    if (flat_name.rfind(prefix, 0) == 0) {
        return root + "." + flat_name.substr(prefix.size());
    }
    return flat_name;
}

string reqservFieldValueExpr(
    const string &root,
    const string &decl_name,
    const string &flat_name
) {
    if (flat_name == decl_name) {
        return root;
    }
    const string member_prefix = decl_name + ".";
    if (flat_name.rfind(member_prefix, 0) == 0) {
        return root + "." + flat_name.substr(member_prefix.size());
    }
    const string index_prefix = decl_name + "[";
    if (flat_name.rfind(index_prefix, 0) == 0) {
        return root + flat_name.substr(decl_name.size());
    }
    return flatFieldValueExpr(root, flat_name);
}

string reqservArraySuffix(uint32_t idx) {
    return "__IDX" + std::to_string(idx);
}

ArgPort procArg(const VulStaticArg &arg, const VulStaticBundleLib &bundlelib) {
    ArgPort port;
    port.name = arg.name;
    port.width = 0;
    port.type = arg.type;
    flatten_type_signature(arg.type, bundlelib, arg.name, port.width, port.flat_fields);
    return port;
}

string reqservValueArgList(const VulStaticReqServ &reqserv) {
    string out;
    for (const auto &param : reqserv.param_order) {
        if (!out.empty()) out += ", ";
        if (param.kind == VulReqServParamKind::Arg) {
            const auto &arg = reqserv.args.at(param.index);
            out += arg.type.toString() + " " + arg.name;
        } else {
            const auto &ret = reqserv.rets.at(param.index);
            out += ret.type.toString() + " & " + ret.name;
        }
    }
    return out;
}

} // namespace detail

} // namespace rtlgen
