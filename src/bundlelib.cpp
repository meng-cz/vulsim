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

#include "bundlelib.h"
#include "errormsg.hpp"
#include "type.h"
#include "vulir/model.hpp"

#include <algorithm>
#include <cctype>
#include <span>

VulStaticTypeSignature parseTypeSignature(const string &type_str, const VulStaticConfigLib &config_lib) {
    const string prefix = string(UIntClassName) + "<";
    if (type_str.starts_with(prefix) && type_str.ends_with('>') && type_str.size() > prefix.size() + 1) {
        auto width = type_str.substr(prefix.size(), type_str.size() - prefix.size() - 1);
        return {string(UIntClassName), calculateConstexprValue(width, config_lib)};
    }
    return {type_str, 0};
}

VulStaticBundle staticalizeBundle(const vulir::Node &node, const VulStaticConfigLib &config_lib) {
    VulStaticBundle result;
    result.name = node.attrs.at("name");
    auto addMember = [&](const string &name, const string &type, std::span<const string> dims) {
        VulErrorContextGuard _err{"staticalizing member " + name};
        VulStaticBundleMember member{name, parseTypeSignature(type, config_lib), {}};
        for (const auto &dim_expr : dims) {
            VulErrorContextGuard _err{"calculating array dimension " + dim_expr};
            member.dims.push_back(calculateConstexprValue(dim_expr, config_lib));
        }
        result.members.push_back(std::move(member));
    };
    if (node.kind == "alias") {
        result.is_alias = true;
        std::span<const string> dims;
        if (node.dims) dims = *node.dims;
        addMember("target", node.attrs.at("type"), dims);
    } else if (node.kind == "struct") {
        for (const auto &member : node.members)
            addMember(member.name, member.type, member.dims);
    } else if (node.kind == "enum") {
        for (const auto &item : node.enum_items) {
            VulErrorContextGuard _err{"staticalizing enum member " + item.name};
            const auto value = item.value ? calculateConstexprValue(*item.value, config_lib) : 0;
            result.enum_members.push_back({item.name, value, item.value.has_value()});
        }
    } else throw VulException("Expected a type declaration, got " + node.kind);
    return result;
}

VulStaticBundleLib mergeStaticBundleLibs(const VulStaticBundleLib &global_lib, const VulStaticBundleLib &local_lib) {
    VulStaticBundleLib merged_lib = global_lib;
    for (const auto &bundle : local_lib) {
        auto iter = std::ranges::find(merged_lib, bundle.name, &VulStaticBundle::name);
        if (iter != merged_lib.end()) {
            *iter = bundle;
        } else {
            merged_lib.push_back(bundle);
        }
    }
    return merged_lib;
}

static uint32_t get_basic_width(const std::string& type) {
    if (const auto width = nativeIntegerWidth(type)) return width;

    auto parse_int_type = [&](const std::string& s, const std::string& prefix) -> uint32_t {
        if (s.rfind(prefix, 0) != 0) return 0;

        size_t pos = prefix.size();

        // 读取数字部分
        size_t num_start = pos;
        while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) {
            ++pos;
        }

        if (num_start == pos) return 0; // 没有数字

        uint32_t bits = std::stoul(s.substr(num_start, pos - num_start));

        // 允许 _t 或没有
        if (pos == s.size()) {
            return bits;
        }
        if (s.substr(pos) == "_t") {
            return bits;
        }

        return 0;
    };

    if (auto bits = parse_int_type(type, "int")) return bits;
    if (auto bits = parse_int_type(type, "uint")) return bits;

    throw VulException("Unsupported type: " + type);
}

void flatten_member(
    const VulStaticBundleMember& m,
    const VulStaticBundleLib& table,
    const std::string& prefix,
    uint32_t& offset,
    std::vector<FlatField>& out
) {
    const auto &type = m.type.type;
    const bool fixed = m.type.uint_length > 0;
    const auto nested = fixed ? table.end() : std::ranges::find(table, type, &VulStaticBundle::name);
    auto expand = [&](auto &self, size_t axis, const string &path) -> void {
        if (axis < m.dims.size()) {
            const auto count = static_cast<uint32_t>(m.dims[axis]);
            for (uint32_t i = 0; i < count; ++i)
                self(self, axis + 1, path + "[" + std::to_string(i) + "]");
            return;
        }
        if (nested != table.end()) {
            flatten_bundle(*nested, table, path, offset, out);
            return;
        }
        const auto width = fixed ? static_cast<uint32_t>(m.type.uint_length) : get_basic_width(type);
        const bool is_signed = !fixed && (type == "char" ? std::is_signed_v<char>
                                                        : type != "bool" && !type.starts_with("u"));
        out.push_back({path, offset, width, fixed, "", is_signed});
        offset += width;
    };
    expand(expand, 0, prefix);
}

void flatten_bundle(
    const VulStaticBundle& bundle,
    const VulStaticBundleLib& table,
    const std::string& prefix,
    uint32_t& offset,
    std::vector<FlatField>& out
) {
    if (bundle.is_alias) {
        const auto& alias_member = bundle.members[0];
        flatten_member(alias_member, table, prefix, offset, out);
        return;
    } else if(!bundle.enum_members.empty()) {
        uint64_t next_value = 0;
        uint64_t max_value = 0;
        for (const auto& enum_member : bundle.enum_members) {
            const uint64_t value = enum_member.has_value
                ? static_cast<uint64_t>(enum_member.value) : next_value;
            max_value = std::max(max_value, value);
            next_value = value + 1;
        }
        // Zero is always representable, including a singleton enum. Negative
        // values conservatively retain all 64 bits of their packed encoding.
        uint32_t w = 1;
        while (w < 64 && (max_value >> w) != 0) ++w;
        out.push_back({prefix, offset, w, false, bundle.name});
        offset += w;
        return;
    } else {
        for (const auto& m : bundle.members) {
            std::string name = prefix.empty() ? m.name : prefix + "." + m.name;
            flatten_member(m, table, name, offset, out);
        }
    }
}
