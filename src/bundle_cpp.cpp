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

#include "bundle_cpp.hpp"

// Keep the bindings used by Clang analysis, SIM and the RTL logic units identical.
namespace vulbundle {
namespace detail {

string _genStaticMemberTypeStr(const VulStaticBundleMember &member) {
    string type_str;
    string base_type = member.type.toString();
    if (!member.dims.empty()) {
        for (const auto &dim : member.dims) {
            type_str += "std::array<";
        }
        type_str += base_type;
        for (uint32_t i = member.dims.size(); i > 0; i--) {
            type_str += ", " + std::to_string(member.dims[i-1]) + ">";
        }
    } else {
        type_str = base_type;
    }
    return type_str;
}

vector<string> _genStaticBundle(const VulStaticBundle &bundle) {
    vector<string> out_lines;

    if (bundle.is_alias) {
        if (!bundle.members.empty()) {
            string alias_target = _genStaticMemberTypeStr(bundle.members[0]);
            out_lines.push_back("using " +  bundle.name + " = " + alias_target + ";\n");
        }
    } else if (!bundle.enum_members.empty()) {
        out_lines.push_back("enum class " + bundle.name + " {\n");
        for (const auto &enum_member : bundle.enum_members) {
            if (enum_member.has_value) {
                out_lines.push_back(CodeTab + enum_member.name + " = " + std::to_string(enum_member.value) + ",\n");
            } else {
                out_lines.push_back(CodeTab + enum_member.name + ",\n");
            }
        }
        out_lines.push_back("};\n");
    } else {
        out_lines.push_back("struct " + bundle.name + " {\n");
        for (const auto &member : bundle.members) {
            string type_str = _genStaticMemberTypeStr(member);
            out_lines.push_back(CodeTab + type_str + " " + member.name + ";\n");
        }
        out_lines.push_back("};\n");
    }

    return out_lines;
}

} // namespace detail

vector<string> genStaticBundle(const VulStaticBundle &bundle) {
    return detail::_genStaticBundle(bundle);
}

} // namespace vulbundle
