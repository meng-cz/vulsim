// Copyright (c) 2026 Meng Chengzhen, in Shandong University
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "bundlelib.h"
#include "module/transactions.hpp"

namespace vuljournal {
// Use the hardware declaration for stable keys. TestMain may have given the
// same positional parameters different names, or interleaved ARG and RESP.
inline string inputsByValue(const VulStaticReqServ &port) {
    string text;
    for (auto param : port.param_order) {
        if (!text.empty()) text += ", ";
        const bool input = param.kind == VulReqServParamKind::Arg;
        const auto &arg = (input ? port.args : port.rets).at(param.index);
        text += arg.type.toString() + (input ? " " : " &") + arg.name;
    }
    return text;
}

inline void query(vector<string> &out, const string &name, const vector<FlatField> &fields) {
    for (const auto &leaf : fields)
        out.push_back("    __vul_journal.field<" + std::to_string(leaf.width) + ">(\"query." +
                      name + leaf.name.substr(5) + "\", " + leaf.name + ", false);\n");
}

struct Port {
    const VulStaticBundleLib &types;
    const VulStaticReqServ &port;
    bool callback;
    string index;
    const VulTempReqServBase *names = nullptr;

    string key() const {
        return "std::string(\"" + string(callback ? "service." : "request.") + port.name +
            "[\") + std::to_string(" + index + ") + \"]\"";
    }
    void fields(vector<string> &out, const string &indent, bool response) const {
        const auto &params = response ? port.rets : port.args;
        for (size_t i = 0; i < params.size(); ++i) {
            const auto &param = params[i];
            const auto &expr = names ? (response ? names->rets : names->args)[i].second : param.name;
            vector<FlatField> leaves;
            uint32_t offset = 0;
            flatten_type_signature(param.type, types, param.name, offset, leaves);
            for (const auto &leaf : leaves) {
                const string access = expr + leaf.name.substr(param.name.size());
                const string label = (response ? ".resp." : ".arg.") + leaf.name;
                out.push_back(indent + "__vul_journal.field<" + std::to_string(leaf.width) + ">(" +
                              key() + " + \"" + label + "\", " + access +
                              (callback == response ? ", true);\n" : ", false);\n"));
            }
        }
    }
    void begin(vector<string> &out, const string &indent) const {
        out.push_back(indent + "__vul_journal.event(" + key() + ");\n");
        fields(out, indent, false);
    }
    void accepted(vector<string> &out, const string &indent, const string &ready) const {
        out.push_back(indent + "__vul_journal.event(" + key() + " + \".accepted\", " + ready + ");\n");
    }
};
} // namespace vuljournal
