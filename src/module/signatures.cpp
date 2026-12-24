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

#include "transactions.hpp"

namespace {
enum class Format { Names, Types, Parameters };

string signature(const VulStaticReqServ &port, Format format) {
    string out;
    for (const auto &param : port.param_order) {
        if (!out.empty()) out += ", ";
        const bool input = param.kind == VulReqServParamKind::Arg;
        const auto &arg = (input ? port.args : port.rets).at(param.index);
        if (format != Format::Names) {
            if (input) out += "const ";
            out += arg.type.toString() + " & ";
        }
        if (format != Format::Types) out += arg.name;
    }
    return out;
}
} // namespace

bool VulStaticReqServ::match(const VulStaticReqServ &a) const {
    if (a.has_handshake != has_handshake) return false;
    if (a.is_arrayed != is_arrayed) return false;
    if (a.array_size != array_size) return false;
    if (a.port_dims != port_dims) return false;
    if (a.args.size() != args.size()) return false;
    for (size_t i = 0; i < a.args.size(); ++i) {
        if (a.args[i].type != args[i].type) return false;
    }
    if (a.rets.size() != rets.size()) return false;
    for (size_t i = 0; i < a.rets.size(); ++i) {
        if (a.rets[i].type != rets[i].type) return false;
    }
    if (a.param_order != param_order) return false;
    return true;
}

string VulStaticReqServ::signatureArgNameList() const {
    return signature(*this, Format::Names);
}

string VulStaticReqServ::signatureArgTypeOnly() const {
    return signature(*this, Format::Types);
}

string VulStaticReqServ::signatureArgOnly() const {
    return signature(*this, Format::Parameters);
}

string VulStaticReqServ::returnType() const {
    return has_handshake ? "bool" : "void";
}

string VulStaticReqServ::signatureNoRetType(const string name_prefix) const {
    return name_prefix + name + "(" + signatureArgOnly() + ")";
}

string VulStaticReqServ::signatureFull(const string name_prefix) const {
    return returnType() + " " + signatureNoRetType(name_prefix);
}
